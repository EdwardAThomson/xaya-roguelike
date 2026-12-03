#ifndef ROG_RULES_HPP
#define ROG_RULES_HPP

namespace rog
{

/**
 * Version handshake between the GSP and its clients.
 *
 * The frontend reimplements the dungeon engine so it can play a run
 * locally, and the GSP replays that run to verify it.  When the two sides
 * disagree about the rules, NOTHING fails at connect time: the player
 * plays a whole run and the settle move is rejected, with the reason in a
 * GSP log line they never see.  These two numbers exist so a client can
 * find that out in the lobby instead, where it costs nobody a run.
 *
 * They are deliberately SEPARATE, because the two kinds of change have
 * different consequences for a client (see docs/PVP_4a_checklist.md, "How
 * we undertake this work"):
 *
 *  - RULES_VERSION covers anything the REPLAY depends on: a draw, an
 *    action, a seed derivation, the round structure, the canonical
 *    encodings, the commitment preimage.  A mismatch means the client's
 *    engine would produce a run this GSP will reject, so the client must
 *    REFUSE TO START a run and say so.  Compare with equality; "newer" is
 *    not "compatible".
 *
 *  - BANKING_VERSION covers what settlement awards: reward pools, the duel
 *    pot and XP, the survival heal, death penalties, timeouts.  The
 *    client's engine is unaffected, so a mismatch is NOT a reason to block
 *    play -- but the client PROJECTS these numbers in its HUD, and a
 *    projection that quietly disagrees with the chain is worse than none.
 *    On a mismatch a client should keep playing and stop predicting.
 *
 * Bump exactly one of them in the same commit as the change it describes.
 * A change that touches both (a new action that also awards something)
 * bumps both.
 */

/**
 * History, so a bump is never guesswork about what it covered:
 *
 *   1  Phase 4a duels.  Commit/reveal round protocol, the per-round
 *      reseed, player-vs-player combat, the commit and reveal log entry
 *      kinds in both the canonical and compact encodings, and the duel
 *      commitment preimage ("rog-duel-commit-v1").
 *   2  Minimal Phase 5: duel spawn spacing and travel.  A duel places
 *      participant i DUEL_SPAWN_SPACING * i walking steps from its entry
 *      anchor instead of on the anchor itself, so the duellists no longer
 *      start in contact, and a new `travel` action walks up to
 *      TRAVEL_MAX_STEPS tiles in one direction as a single log entry
 *      (canonical "travel dx dy", compact "t<numpad digit>").  Both change
 *      what the replay produces: the pinned duel parity vectors move, and
 *      a client that does not implement them would have its settlement
 *      rejected after the player had already played the run.  Solo and
 *      co-op placement are untouched, as is participant 0 in a duel.
 *   3  Fog duels (SPEC_psi_fog_duels.md).  A duel visit may carry
 *      `visits.fog`, and the replay of one differs from a 4a duel in four
 *      ways: the arena spawns no monsters and no ground items; participant
 *      1 is placed on the first tile of the spacing walk that participant
 *      0 does not see; a round that starts with the duellists out of
 *      sight of each other (the symmetric `Sees`, SIGHT_RADIUS 8) is
 *      hidden, and its moves and travels are walked in lockstep sub-steps
 *      and cut at the first one with contact instead of being applied in
 *      canonical order; and travel's opponent stop uses `Sees`.  The log
 *      format, the commitment preimage and every encoding are unchanged,
 *      and a visit without the flag replays exactly as under version 2,
 *      so no existing vector moves.  The bump is still required: a
 *      version 2 client can JOIN a fog duel it has no rules for, and
 *      would play a run this GSP rejects.
 *   4  The Phase 5 batch (docs/ENGINE_BATCH_checklist.md), one bump for
 *      all of it.  Join in progress (SPEC_multiplayer_coop.md section 12):
 *      a co-op participant may carry a join index, and is pending -- off
 *      the board, no turns, ignored by monsters and by the spawn clear --
 *      until the merged log reaches exactly that length, when they are
 *      placed at their entry gate by a ring scan that treats every active
 *      participant and living monster as occupied; and canonical
 *      participant order becomes join index, then name, so a late joiner
 *      never renumbers a checkpointed action.  Every participant of a run
 *      without a late joiner has index 0, so those replay exactly as under
 *      version 3 and no existing vector moves for this item.
 *      Walking past each other: in co-op, a move into an active ally's
 *      tile swaps the two instead of being blocked.  In a duel, a bump is
 *      judged against the positions the round OPENED with: a move into
 *      the opponent's round-open tile is an attack (it lands even if they
 *      moved off it earlier in the round), a tile the opponent entered
 *      this round is a plain blocked move, and a travel step onto the
 *      opponent's round-open tile stops the travel.  No pinned duel or fog
 *      vector moves, because none of them contains such a bump.
 *      Fresh per-visit seed: the game stream (monsters, floor loot, every
 *      draw of the run) is seeded from seed ":game:" depth ":" RunSalt,
 *      where the run salt is the visit id and the hash of the block the
 *      visit went active in (`run_salt` in the RPC).  The map keeps its
 *      own unsalted stream, so a segment's geography never changes.  The
 *      pinned fixtures call the engine without a salt and do not move;
 *      every live visit has one.
 *      Monster scaling: a co-op run spawns ScaledMonsterCount = base *
 *      (n + 1) / 2 for the n participants who walk in at the start, each
 *      later arrival adds their seat's share drawn at their walk-in (never
 *      within Manhattan 5 of anyone active), and the opening clear is
 *      around each entry spot rather than each participant, so a party at
 *      one gate clears one patch.  Solo and duel populations are
 *      unchanged; the two-player co-op vectors re-pin (their logs are
 *      regenerated by GreedyCoopLog in tests/coop_parity_tests.cpp).
 *      It also changes what a run pays per head, so it bumps
 *      BANKING_VERSION too (5).
 */
constexpr int RULES_VERSION = 4;

/**
 * History:
 *
 *   1  Phase 4a settlement.  The duel pot payout, DUEL_XP_BASE, the burned
 *      rake, DUEL_ABANDON_TIMEOUT, the clearance-scaled survival heal, and
 *      a duel win taking no heal at all.
 *   2  Asymmetric duel stakes.  Duellists need not match: the host sets a
 *      floor (`visits.min_stake`) rather than a price, each participant
 *      escrows their own amount (`visit_participants.stake`), the pot is
 *      the sum, and a void refunds each of them exactly what they put in
 *      instead of splitting the pot proportionally.  The replay is
 *      untouched, so RULES_VERSION does not move.
 *   3  Item stakes.  A duellist may stake bag rows as well as gold
 *      (`stake_items` on `v` and `j`), valued at ItemDef.value times
 *      quantity against the host's floor.  The rows are escrowed on the
 *      inventory row itself, a void returns the exact rows, and the
 *      winner receives them BEFORE the run's own loot is banked so that
 *      won property never overflows into the drop path.  Joining is
 *      refused when either side lacks the bag space to receive what the
 *      other put up.  The replay is untouched, so RULES_VERSION does not
 *      move.
 *   4  Opening confirms.  Activating a multiplayer visit records a
 *      length-0 settle-confirm for every participant, so a player who
 *      submits a join and then never runs a client still sits inside the
 *      staleness machinery.  Without it they left no consent at all, and
 *      the other side could not fight, concede or settle: the stake was
 *      locked until the DUEL_ABANDON_TIMEOUT void a thousand blocks later,
 *      which is a cheap grief to run against someone else's stake.  A real
 *      client sends the same confirm moments later and it is a harmless
 *      duplicate.  The replay is untouched, so RULES_VERSION does not move.
 *   5  Rewards scale with the party (ENGINE_BATCH group D).  A co-op run's
 *      population, and with it the xp and gold pools, grows by half the
 *      solo count per extra participant (base * (n + 1) / 2), and each
 *      visit is freshly populated.  Settlement's own formulas are
 *      unchanged, but a client projecting a run's worth from the solo
 *      count would now be wrong, which is what this number is for.  The
 *      replay side of the same change is RULES_VERSION 4.
 *   6  Public treasure chests (SPEC_chests.md, layer 1).  Each participant
 *      of a solo or co-op run who walked in at or above the network's
 *      --chests_height carries a chest anchor, and a survived settlement
 *      banks one item for every one of their chests the replay shows them
 *      standing on, through the ordinary loot path.  The replay itself is
 *      untouched (chests draw nothing and block nothing), so no pinned
 *      vector moves and RULES_VERSION does not move.
 */
constexpr int BANKING_VERSION = 6;

} // namespace rog

#endif // ROG_RULES_HPP
