#ifndef ROG_MOVEPROCESSOR_HPP
#define ROG_MOVEPROCESSOR_HPP

#include "dungeongame.hpp"
#include "features.hpp"
#include "moveparser.hpp"

#include <json/json.h>
#include <sqlite3.h>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace rog
{

/**
 * Pro-rata pool split (SPEC_multiplayer_coop.md section 5a): each index
 * gets floor(pool * damages[i] / totalDamage); the leftover units go one
 * each to the largest remainders, ties to the lower index.  All-zero
 * damages yield all-zero shares.  Exact integer math, shared by the
 * settlement verification here and the client's claims computation.
 */
std::vector<int64_t> SplitPool (int64_t pool,
                                 const std::vector<int64_t>& damages);

/**
 * Percent of max HP recovered on a surviving settlement, scaled by how
 * much of the segment the run actually cleared.
 *
 *   heal = SURVIVAL_HEAL_PERCENT * min(1, slain / (3/4 * spawned))
 *
 * Reaching three quarters of the visit's monsters pays the full heal;
 * below that it scales down smoothly.  Deliberately NOT a cliff at three
 * quarters: a cliff inverts the incentive at the boundary, where a player
 * takes a fight they should walk away from purely to cross it.
 *
 * A visit whose monsters were all culled at spawn (none to fight) counts
 * as fully cleared.  Exact integer math -- every node must agree, so no
 * floating point.  Mirrored by the frontend HUD, which can only PROJECT
 * the heal mid-run; the number finalises at settlement.
 */
int64_t SurvivalHealPercent (int monstersSlain, int monstersSpawned);

/**
 * Canonical one-line encoding of a merged-log entry (spec section 7):
 * "<i> <type>[ <args>]\n" with the wire type name and space-separated
 * arguments.  Mirrored byte-for-byte by the frontend (settle.ts).
 */
std::string CanonicalActionLine (int actor, const Action& a);

/**
 * Canonical settlement-consent hash (spec section 7): SHA-256 hex over
 * "rog-settle-v1\n<visitId>\n" and one canonical line per merged-log
 * entry.  This is what the `sc` confirm move carries and what the
 * multiplayer `s` settle checks the confirms against.
 */
std::string SettleLogHash (int64_t visitId,
                           const std::vector<LoggedAction>& merged);

/**
 * Parses the compact settlement encoding (docs/STRATEGY_action_proofs.md,
 * option A; SPEC_multiplayer_coop.md section 6): entries separated by ';',
 * each "[<i>:]<code><args>[*<count>]" with codes m<numpad digit> (move),
 * t<numpad digit> (travel), p (pickup), w (wait), g (gate), u<item> (use), e<rowid>,<slot> (equip),
 * q<rowid> (unequip).  The actor prefix is required iff `withActor`.
 * Repeats expand before anything else sees the log, so the canonical hash
 * lines are unaffected.  Returns false on any malformed input.
 */
bool ParseCompactActions (const std::string& text, bool withActor,
                          std::vector<LoggedAction>& out);

/**
 * Parses a settlement's `actions` field in either form: the verbose JSON
 * array of action objects (with "i" iff `withActor`), or the compact
 * string.  Returns false on any malformed entry.
 */
bool ParseSettlementActions (const Json::Value& v, bool withActor,
                             std::vector<LoggedAction>& out);

/**
 * Processor for moves in confirmed blocks.  Validates via MoveParser
 * and then mutates the game-state database.
 */
class MoveProcessor : private MoveParser
{

private:

  /** Next visit ID (monotonic counter, deterministic across nodes).  */
  int64_t& nextVisitId;

  /** Hash of the block being processed (see the constructor).  */
  const std::string currentHash;

  /** This network's feature switches (SPEC_chests.md section 7).  */
  const Features features;

  /**
   * Writes a participant's chest anchor (SPEC_chests.md section 2) when
   * chests are active at this height.  Called by every move that adds a
   * participant to a solo or co-op visit; never for a duel.
   */
  void StoreChestAnchor (int64_t visitId, const std::string& name);

  /** The run salt of a visit: its id and `started_hash` (RunSalt).  */
  std::string VisitRunSalt (int64_t visitId);

  /** Moves the player to a segment coordinate.  */
  void SetPlayerSegment (const std::string& name, const SegmentKey& seg);

  /**
   * Settles the run a player is walking out of, for a move that carries a
   * settlement and then does something else: a gate-walk, or hosting or
   * joining a co-op run.  Verifies the replay and that its exit gate is
   * `dir`.  Returns false (having logged) if there is no active run to
   * settle, the replay is rejected, or the gate does not match; the caller
   * must then abort without taking its next step.
   */
  bool SettleThroughGate (const std::string& name, const std::string& dir,
                          const Json::Value& settlement);

  /**
   * Records the bidirectional gate link between two neighbouring segments.
   * Each direction is inserted only if that (segment, direction) has no link
   * yet, so an existing link is never overwritten.
   */
  void LinkSegments (const SegmentKey& from, const std::string& fromDir,
                     const SegmentKey& to, const std::string& toDir);

  /**
   * Inserts the starting items for a newly registered player.
   */
  void GiveStartingItems (const std::string& name);

  /**
   * Returns the number of participants currently in a visit.
   */
  int64_t CountParticipants (int64_t visitId);

  /** Returns the coordinate a visit is on (the hub if it does not exist).  */
  SegmentKey VisitSegment (int64_t visitId);

  /**
   * Returns the max_players for a visit (from its parent segment).
   */
  int64_t GetMaxPlayers (int64_t visitId);

  /** A visit's mode, "coop" or "duel" (SPEC_multiplayer_pvp.md).  */
  std::string VisitMode (int64_t visitId);

  /** Whether a visit is a fog duel (SPEC_psi_fog_duels.md section 2):
      committed on the visit row when it was opened, never claimed.  */
  bool VisitFog (int64_t visitId);

  /** A visit's per-participant stake, and the escrow it has collected.  */
  int64_t VisitStake (int64_t visitId);
  int64_t VisitPot (int64_t visitId);

  /**
   * Moves `stake` gold out of a player's balance and into escrow.
   * Returns false, having changed nothing, if they cannot cover it --
   * escrow must never be able to overdraw, so this is checked again here
   * even though the parser already refused the move.
   */
  bool DeductStake (const std::string& name, int64_t stake);

  /**
   * True when `rowid` is a bag row owned by `name` and not already held in
   * escrow, i.e. a row that may be staked.  Equipped gear is deliberately
   * not stakeable (decision 1): a player who wants to wager their sword
   * unequips it first, which keeps the free-space arithmetic a plain row
   * count and keeps settlement out of the business of transferring the
   * armor a dying player is standing in.
   */
  bool StakeableRow (const std::string& name, int64_t rowid);

  /** True when a row is held in escrow by some duel.  */
  bool RowInEscrow (int64_t rowid);

  /**
   * True when every row in `rowids` is distinct and stakeable by `name`.
   * Callers run this before anything else moves, because escrow has no
   * unwind: a stake half-taken is rows locked to a visit that never
   * opened.
   */
  bool StakeRowsValid (const std::string& name,
                       const std::vector<int64_t>& rowids);

  /**
   * The gold worth of a set of inventory rows, `ItemDef.value` times
   * quantity summed over them.  `ItemDef.value` is the only common scale
   * the game has, and it is what an item stake is measured against
   * `visits.min_stake` with (decision 2).  Rows that do not resolve to a
   * known item contribute nothing.
   */
  int64_t ItemStakeValue (const std::vector<int64_t>& rowids);

  /**
   * Puts `rowids` into escrow for `visitId`.  All-or-nothing: every row is
   * validated before any is touched, so a stake that names one bad row
   * leaves nothing locked.  Returns false, having changed nothing, if a
   * row is repeated, is not owned by `name`, is equipped, or is already
   * escrowed.
   */
  bool DeductItemStake (const std::string& name, int64_t visitId,
                        const std::vector<int64_t>& rowids);

  /**
   * Releases every row a visit holds back to its owner: the item half of
   * a void or cancel.  The rows go back by identity, keeping their rowid,
   * because a player who staked a specific sword is owed that sword and
   * not one of equal value (decision 4).
   */
  void RefundItemStakes (int64_t visitId);

  /**
   * Hands every row a visit holds to `winner` and clears the escrow.
   * Must run BEFORE a settlement banks the run's own loot, so the staked
   * rows take the free space the entry check reserved for them and it is
   * found treasure that overflows, never won property (checklist item 14).
   */
  void AwardItemStakes (int64_t visitId, const std::string& winner);

  /**
   * How many free bag rows `name` would need for the rows escrowed to
   * `visitId` to fit: one per non-stackable row, plus one per stackable
   * item they do not already hold a bag stack of (a stack merges into the
   * existing row and costs nothing).  The entry check compares this with
   * the space they have (checklist item 10).
   */
  int64_t RowsNeededFor (const std::string& name, int64_t visitId);

  /**
   * The same count for an explicit list of rows, so a stake can be sized
   * BEFORE it is escrowed.  Rows `name` already owns cost nothing.
   */
  int64_t RowsNeededForList (const std::string& name,
                             const std::vector<int64_t>& rowids);

  /**
   * Returns a visit's whole pot to its initiator and zeroes it: the
   * refund path for an open duel that is cancelled or times out with no
   * opponent (spec section 5).  No-op for a visit with no pot.
   */
  /**
   * Writes a length-0 settle-confirm for every participant when a visit
   * activates, so a participant who never runs a client still sits inside
   * the staleness machinery instead of freezing their opponent until the
   * void timeout.
   */
  void RecordActivationConfirms (int64_t visitId);

  /**
   * Pins every pending join of a co-op run in progress to the length of the
   * host's confirm just recorded, and gives each joiner an implicit opening
   * confirm at that length (SPEC_multiplayer_coop.md section 12).  Does
   * nothing for a confirm from anyone but the host.
   */
  void ResolvePendingJoins (const std::string& name, int64_t visitId,
                            const std::string& hash, int64_t len);

  void RefundPot (int64_t visitId);

  /**
   * Returns each participant's own stake and zeroes the pot: the refund
   * for a duel that neither side could settle (spec section 12.5).  A pot
   * that does not divide evenly across the participants (possible only if
   * the arena filled unevenly) leaves the remainder with the initiator,
   * so no gold is created or destroyed.
   */
  void RefundStakesToParticipants (int64_t visitId);

  /**
   * Recalculates max_hp from base constitution + equipment bonuses.
   * Called after equip/unequip to keep HP in sync with gear changes.
   */
  void RecalcMaxHp (const std::string& name);

  /**
   * Verifies and applies a dungeon settlement (XP/gold/loot credit,
   * visit closed, segment confirmed, death penalty if !survived) but
   * does NOT update the player's current_segment based on the replay's
   * exit gate.  The caller is responsible for setting position.
   *
   * Returns the replay's exit gate (empty string if the player died)
   * when the settlement was accepted, or std::nullopt if the replay
   * disagreed with the claimed results (move rejected, no state changes).
   *
   * Used by both ProcessExitChannel (which then sets position from the
   * replayed exit gate) and ProcessGateWalk (which uses the player's
   * declared direction to decide the destination).
   */
  std::optional<std::string> ApplySettlementBody (
      const std::string& name, int64_t visitId,
      const Json::Value& results, const Json::Value& actions);

  /**
   * Replay-verified outcome for one player of a settled run, as banked by
   * BankPlayerSettlement.  `lootDelta` is collected minus starting potions
   * (item id -> net quantity), applied to the inventory only on survival.
   */
  struct SettledOutcome
  {
    bool survived;
    int64_t xp;
    int64_t gold;
    int64_t kills;
    int64_t hpRemaining;
    std::string exitGate;
    std::map<std::string, int> lootDelta;
    std::vector<std::pair<int64_t, std::string>> finalInventory;
    /** "won" or "lost" for a duel, empty for a co-op run.  */
    std::string duel;
    /** Percent of max HP to recover on a surviving settlement (see
        SurvivalHealPercent).  0 for a duel win: the heal is exploration
        sustain for a surviving gate-walk, and a duel winner never walks
        through a gate.  Ignored when !survived.  */
    int64_t healPercent = 0;
  };

  /**
   * Adds the chests participant i reached in a verified replay to their
   * outcome's loot, and records them in `chest_claims` (SPEC_chests.md
   * section 6).  Only on a survived outcome, and only for a participant
   * with a chest anchor.  `entryDir` is the entry direction the replay
   * placed them with.
   */
  void PayChests (const DungeonGame& game, int i, const std::string& name,
                  int64_t visitId, int depth, const std::string& entryDir,
                  SettledOutcome& outcome);

  /**
   * Banks one player's replay-verified settlement outcome: final loadout
   * writeback, visit_results row, loot delta (on survival), the stats
   * update with death penalty and survival heal, death knock-back, and
   * XP/level-ups.  Shared by the solo path (ApplySettlementBody) and the
   * multiplayer path (ProcessSettle); does NOT touch the visit row or the
   * segment (the caller owns those, they are per-visit not per-player).
   */
  void BankPlayerSettlement (const std::string& name, int64_t visitId,
                             const SettledOutcome& outcome,
                             const SegmentKey& seg,
                             const std::string& entryDir);

  /**
   * Moves the player to the segment on the other side of `exitGate` from
   * `visitSeg`, which is simply the neighbouring coordinate.  No-op if that
   * cell holds no segment (and is not the hub).
   */
  void UpdatePositionFromExitGate (const std::string& name,
                                    const SegmentKey& visitSeg,
                                    const std::string& exitGate);

  /**
   * Deletes a provisional (confirmed=0) segment, along with its gates
   * and links.  No-op if the segment is confirmed.  Used in two
   * places:
   *
   *   - When a settlement is processed with survived=false (voluntary
   *     forfeit or force-settle timeout): the discoverer abandoned the
   *     attempt, so we free the world coord immediately instead of
   *     waiting ~300 blocks for the time-based pruner.  Prevents the
   *     "perpetual re-entry to hold a coord" griefing path.
   *   - The time-based pruner (in ProcessTimeouts) still runs, for
   *     segments that were never even entered.
   */
  void PruneProvisionalSegment (const SegmentKey& seg);

  /**
   * On death, relocate the player to the segment they came from (across the
   * gate they entered through) instead of teleporting to the hub, which would
   * be a free fast-travel exploit.  Opens a fresh solo run there, spawned at
   * that segment's gate facing the segment they died in.  No-op (leaving the
   * caller's hub default) when there is no such link, i.e. they died on the
   * first dive out of the hub.  The death penalty (half HP, gold loss) must
   * already be applied; this only relocates.
   */
  void RespawnAfterDeath (const std::string& name, const SegmentKey& diedSeg,
                          const std::string& entryDir);

protected:

  void ProcessRegister (const std::string& name) override;
  void ProcessDiscover (const std::string& name, int depth,
                         const std::string& txid,
                         const std::string& dir) override;
  void ProcessVisit (const std::string& name,
                      const SegmentKey& seg,
                      const std::string& dir,
                      const Json::Value& settlement,
                      const std::string& mode,
                      int64_t stake,
                      int64_t minStake,
                      const std::vector<int64_t>& stakeItems,
                      bool fog) override;
  void ProcessJoin (const std::string& name, int64_t visitId,
                     const std::string& dir,
                     const Json::Value& settlement,
                     int64_t stake,
                     const std::vector<int64_t>& stakeItems) override;
  void ProcessLeave (const std::string& name, int64_t visitId) override;
  void ProcessSettle (const std::string& name, int64_t visitId,
                      const Json::Value& results,
                      const Json::Value& actions,
                      int64_t soloFrom) override;
  void ProcessSettleConfirm (const std::string& name, int64_t visitId,
                             const std::string& hash, int64_t len) override;
  void ProcessAllocateStat (const std::string& name,
                             const std::string& stat) override;
  void ProcessTravel (const std::string& name,
                       const std::string& dir,
                       const std::string& txid) override;
  void ProcessUseItem (const std::string& name,
                        const std::string& itemId) override;
  void ProcessEquip (const std::string& name,
                      int64_t rowid, const std::string& slot) override;
  void ProcessUnequip (const std::string& name, int64_t rowid) override;
  void ProcessDiscardItem (const std::string& name, int64_t rowid) override;
  void ProcessEnterChannel (const std::string& name,
                             const SegmentKey& seg,
                             const std::string& entryDir) override;
  void ProcessExitChannel (const std::string& name,
                            int64_t visitId,
                            const Json::Value& results,
                            const Json::Value& actions) override;
  void ProcessGateWalk (const std::string& name,
                         const std::string& txid,
                         const std::string& dir,
                         const Json::Value& settlement) override;

public:

  /**
   * `blockHash` is the hash of the block being processed.  A visit that
   * goes active in it records the hash as `started_hash`, the chain's half
   * of its run salt (ENGINE_BATCH item 19).
   */
  MoveProcessor (sqlite3* d, unsigned height, int64_t& nextVisId,
                 const std::string& blockHash = "",
                 const Features& f = Features ())
    : MoveParser(d, height), nextVisitId(nextVisId), currentHash(blockHash),
      features(f)
  {}

  /** Blocks before an open visit expires (not enough players joined).  */
  static constexpr unsigned VISIT_OPEN_TIMEOUT = 100;

  /**
   * Abandonment window (SPEC_multiplayer_coop.md section 11): a
   * participant may settle a co-op visit unilaterally from a partner's
   * last checkpoint only once that checkpoint is at least this many
   * blocks old.  A live partner keeps checkpointing, so a stale one is
   * gone.  Consensus constant.
   */
  static constexpr unsigned ABANDON_WINDOW_BLOCKS = 20;

  /** Blocks before a solo active visit force-settles.  */
  static constexpr unsigned SOLO_VISIT_ACTIVE_TIMEOUT = 200;

  /** Blocks before a multiplayer active visit force-settles.  */
  static constexpr unsigned VISIT_ACTIVE_TIMEOUT = 1000;

  /**
   * Blocks before an active DUEL that neither side has settled is voided
   * and both stakes refunded (SPEC_multiplayer_pvp.md section 12.5).
   * Co-op's "an abandoned run on a confirmed segment stays active
   * forever" rule is tolerable when nothing is at stake; with gold in
   * escrow it is not, so this is the one timeout a duel needs that a
   * co-op run does not.  Comfortably longer than ABANDON_WINDOW_BLOCKS,
   * because the ordinary remedy for a staller is for the opponent to
   * settle unilaterally and win -- this only catches a pot NEITHER side
   * can claim.  Consensus constant.
   */
  static constexpr unsigned DUEL_ABANDON_TIMEOUT = 1000;

  /**
   * XP the winner of a duel gains per level of the loser (spec section
   * 5).  A settlement-layer tunable outside the replay, so it can be
   * retuned by coordinated upgrade without breaking already-settled
   * duels.  The loser gains nothing from the duel itself.
   */
  static constexpr int64_t DUEL_XP_BASE = 20;

  /**
   * Protocol rake on a duel pot, in percent.  0 in Phase 4a; like the
   * co-op pool split this is outside the replay.
   */
  static constexpr int64_t DUEL_RAKE_PERCENT = 0;

  /** Cooldown blocks between segment discoveries.  */
  static constexpr unsigned DISCOVERY_COOLDOWN = 50;

  /** HP formula constants.  */
  static constexpr int BASE_HP = 50;
  static constexpr int HP_PER_CON = 5;

  /** Health potion heal amount.  */
  static constexpr int POTION_HEAL = 25;

  /**
   * Survival heal: percent of max HP recovered on top of the HP carried
   * out of a surviving run.  Introduced by the exploration-first rebalance
   * to stop HP erosion capping how deep one expedition can go; scaled by
   * segment clearance (SurvivalHealPercent) so that stepping straight back
   * out through the gate you came in by no longer pays for it.  Applied
   * on-chain AFTER the replay, so it is not part of the replay or parity.
   */
  static constexpr int64_t SURVIVAL_HEAL_PERCENT = 30;

  /**
   * Fraction of a visit's monsters that must be killed for the full
   * survival heal, as numerator/denominator (3/4).
   */
  static constexpr int64_t FULL_HEAL_CLEARANCE_NUM = 3;
  static constexpr int64_t FULL_HEAL_CLEARANCE_DEN = 4;

  /** Random encounter constants for overworld travel.  */
  static constexpr int ENCOUNTER_CHANCE = 20;
  static constexpr int ENCOUNTER_MIN_DMG = 5;
  static constexpr int ENCOUNTER_MAX_DMG = 15;

  MoveProcessor () = delete;
  MoveProcessor (const MoveProcessor&) = delete;
  void operator= (const MoveProcessor&) = delete;

  /**
   * Processes all moves from a block, then runs timeout processing.
   */
  void ProcessAll (const Json::Value& moves);

  /**
   * Expires open visits that have been waiting too long and
   * force-settles active visits that have exceeded the active timeout.
   * Called automatically at the end of ProcessAll.
   */
  void ProcessTimeouts ();

};

} // namespace rog

#endif // ROG_MOVEPROCESSOR_HPP
