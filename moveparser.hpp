#ifndef ROG_MOVEPARSER_HPP
#define ROG_MOVEPARSER_HPP

#include "segmentkey.hpp"

#include <json/json.h>
#include <sqlite3.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace rog
{

/** The longest name a player may register, in bytes.  */
constexpr size_t MAX_PLAYER_NAME_BYTES = 32;

/**
 * Whether `name` may be registered as a player: 1 to
 * MAX_PLAYER_NAME_BYTES bytes, each an ASCII letter, a digit, '_', '-' or
 * '.'.
 *
 * The chain itself accepts almost anything as a name (any codepoint from
 * U+0020 up), and a player's name is drawn by every client that meets
 * them: in lobbies, on duel offers, in logs.  A name holding markup is an
 * attack on those clients, and one holding look-alike, invisible or
 * direction-changing characters is a way to pass for somebody else in a
 * game where people stake gold on who they are duelling.  Rather than
 * depend on every client escaping and disambiguating, such a name never
 * becomes a player.  The check is on bytes, so every multi-byte UTF-8
 * sequence is refused, and it reads no locale.
 *
 * It gates registration only.  Every other move requires a registered
 * player, so a name that fails this can do nothing in the game.
 */
bool IsValidPlayerName (const std::string& name);

/**
 * Checks whether a player with the given name exists in the database.
 */
bool PlayerExists (sqlite3* db, const std::string& name);

/**
 * Checks whether a player is currently participating in any open or active
 * visit.
 */
bool PlayerInActiveVisit (sqlite3* db, const std::string& name);

/**
 * The gold worth of the bag rows `rowids` names, counting only rows the
 * player actually owns, holds in the bag, and has not already staked
 * elsewhere.  Worth is `ItemDef.value` times quantity, the only common
 * scale the game has, and it is what an item stake is measured against a
 * duel's floor with (docs/PVP_item_staking_checklist.md, decision 2).
 *
 * Rows that fail any of those tests contribute NOTHING rather than
 * failing outright, so a stake naming someone else's sword simply is not
 * worth anything and falls below the floor.  Escrow refuses it properly a
 * moment later; this only has to keep the floor comparison honest.
 */
int64_t StakeItemsValue (sqlite3* db, const std::string& name,
                         const std::vector<int64_t>& rowids);

/**
 * Checks whether a player is currently inside a channel session.
 */
bool PlayerInChannel (sqlite3* db, const std::string& name);

/**
 * Returns the world coordinate the player is currently on.  A player who
 * does not exist reads as the hub, (0, 0).
 */
SegmentKey CurrentSegment (sqlite3* db, const std::string& name);

/**
 * Checks whether a segment exists at the given coordinate.  The hub, (0, 0),
 * has no row in `segments` and so reads as non-existent here; callers that
 * accept the hub test for it explicitly.
 */
bool SegmentExists (sqlite3* db, const SegmentKey& seg);

/**
 * Checks whether a segment has a gate in the given direction.  The hub has
 * all four and no `segment_gates` rows, so callers test IsHub() first.
 */
bool GateExists (sqlite3* db, const SegmentKey& seg, const std::string& dir);

/**
 * Checks whether a segment exists and is confirmed.  The hub counts as
 * confirmed (it is the one place that always exists).
 */
bool SegmentConfirmed (sqlite3* db, const SegmentKey& seg);

/**
 * Core move parser and validator.  Validates moves against the current
 * database state and dispatches to virtual Process* methods that subclasses
 * implement to either update the DB or track pending state.
 */
class MoveParser
{

private:

  void HandleOperation (const std::string& name, const std::string& txid,
                        const Json::Value& mv);

  void HandleRegister (const std::string& name, const Json::Value& op);
  void HandleDiscover (const std::string& name, const std::string& txid,
                       const Json::Value& op);
  void HandleVisit (const std::string& name, const Json::Value& op);
  void HandleJoin (const std::string& name, const Json::Value& op);
  void HandleLeave (const std::string& name, const Json::Value& op);
  void HandleSettle (const std::string& name, const Json::Value& op);
  void HandleSettleConfirm (const std::string& name, const Json::Value& op);
  void HandleAllocateStat (const std::string& name, const Json::Value& op);
  void HandleTravel (const std::string& name, const std::string& txid,
                     const Json::Value& op);
  void HandleUseItem (const std::string& name, const Json::Value& op);
  void HandleEquip (const std::string& name, const Json::Value& op);
  void HandleUnequip (const std::string& name, const Json::Value& op);
  void HandleDiscard (const std::string& name, const Json::Value& op);
  void HandleEnterChannel (const std::string& name, const Json::Value& op);
  void HandleExitChannel (const std::string& name, const Json::Value& op);
  void HandleGateWalk (const std::string& name, const std::string& txid,
                       const Json::Value& op);

protected:

  /** The database handle used for reading current state.  */
  sqlite3* db;

  /** Current block height.  */
  unsigned currentHeight;

  virtual void ProcessRegister (const std::string& name) = 0;
  virtual void ProcessDiscover (const std::string& name, int depth,
                                 const std::string& txid,
                                 const std::string& dir) = 0;
  /**
   * Hosts a run on `seg`.  `mode` is "coop" or "duel" and `stake` the gold
   * each side of a duel antes (0 outside a duel); see
   * SPEC_multiplayer_pvp.md section 1.  `fog` is true only for a fog duel
   * (SPEC_psi_fog_duels.md section 2); the parser never passes it with
   * any other mode.
   */
  virtual void ProcessVisit (const std::string& name,
                              const SegmentKey& seg,
                              const std::string& dir,
                              const Json::Value& settlement,
                              const std::string& mode,
                              int64_t stake,
                              int64_t minStake,
                              const std::vector<int64_t>& stakeItems,
                              bool fog) = 0;
  /**
   * `stake` is what THIS joiner escrows.  Duel stakes need not match: the
   * host sets a floor (`min_stake`), not a price, so a weaker player can
   * take a cheap shot at a strong one and the pot is the sum of what both
   * put up (SPEC_multiplayer_pvp.md section 5).
   */
  virtual void ProcessJoin (const std::string& name, int64_t visitId,
                             const std::string& dir,
                             const Json::Value& settlement,
                             int64_t stake,
                             const std::vector<int64_t>& stakeItems) = 0;
  virtual void ProcessLeave (const std::string& name, int64_t visitId) = 0;
  /**
   * Multiplayer settlement: `results` is the per-participant claims array
   * and `actions` the merged action log (entries carry the acting
   * participant's canonical index "i"; see SPEC_multiplayer_coop.md).
   */
  virtual void ProcessSettle (const std::string& name, int64_t visitId,
                               const Json::Value& results,
                               const Json::Value& actions,
                               int64_t soloFrom) = 0;

  /**
   * Multiplayer settlement consent: the sender agrees to the first `len`
   * actions of the merged log, whose canonical hash is `hash`, for the
   * given visit (a checkpoint, or the whole log at the end).
   */
  virtual void ProcessSettleConfirm (const std::string& name,
                                      int64_t visitId,
                                      const std::string& hash,
                                      int64_t len) = 0;
  virtual void ProcessAllocateStat (const std::string& name,
                                     const std::string& stat) = 0;
  virtual void ProcessTravel (const std::string& name,
                               const std::string& dir,
                               const std::string& txid) = 0;
  virtual void ProcessUseItem (const std::string& name,
                                const std::string& itemId) = 0;
  virtual void ProcessEquip (const std::string& name,
                              int64_t rowid, const std::string& slot) = 0;
  virtual void ProcessUnequip (const std::string& name, int64_t rowid) = 0;
  virtual void ProcessDiscardItem (const std::string& name, int64_t rowid) = 0;
  virtual void ProcessEnterChannel (const std::string& name,
                                     const SegmentKey& seg,
                                     const std::string& entryDir) = 0;
  virtual void ProcessExitChannel (const std::string& name,
                                    int64_t visitId,
                                    const Json::Value& results,
                                    const Json::Value& actions) = 0;

  /**
   * Atomic gate-walk: settles the current dungeon (if any), then transits
   * to the neighbouring segment in the given direction (discovering it
   * first if it doesn't exist) and enters its channel.  See
   * MoveProcessor::ProcessGateWalk for the dispatch table.  `settlement`
   * is the {results, actions} object when the player is in a channel,
   * or Json::Value::nullSingleton () when walking from the hub.
   */
  virtual void ProcessGateWalk (const std::string& name,
                                 const std::string& txid,
                                 const std::string& dir,
                                 const Json::Value& settlement) = 0;

public:

  MoveParser (sqlite3* d, unsigned height)
    : db(d), currentHeight(height)
  {}

  virtual ~MoveParser () = default;

  MoveParser () = delete;
  MoveParser (const MoveParser&) = delete;
  void operator= (const MoveParser&) = delete;

  /**
   * Processes a single move from the block's moves array.
   */
  void ProcessOne (const Json::Value& obj);

};

} // namespace rog

#endif // ROG_MOVEPARSER_HPP
