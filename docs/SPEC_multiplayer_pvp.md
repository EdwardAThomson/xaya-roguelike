# SPEC: 1v1 duels (PvP), Phase 4

_Status: **adopted** 2026-09-15; **Phase 4a shipped** 2026-12-01. The
backend implements the schema,
moves and escrow, the engine (commit/reveal rounds, per-round reseed,
player-vs-player combat, concession, death ordering), settlement, and the
cross-language parity vectors. The frontend half -- `combat.ts`, the duel
mode of the session engine, `settle.ts`, the transport's two message kinds,
the runner's three-step round and the UI -- is built too, and reproduces the
vectors in `tests/duel_parity_tests.cpp` byte-for-byte, so a duel is
playable. Both halves are merged to `main` (2026-09-19, item stakes
2026-10-01), the two-browser Playwright run passes both scenarios (a
fought-out duel and a stall resolved by abandonment), and both suites run
together are green. The devnet smoke and adversarial tests fight, cheat
and settle a staked duel against a real chain, and the e2e checks that
staked items change hands (`docs/PVP_4a_checklist.md` items 19 and 20).
Written as the Phase 0 of Phase 4 in ROADMAP.md, the way
`SPEC_multiplayer_coop.md` preceded the co-op code. Every question that was open in the draft is
answered in section 12, so the consensus-critical parts (sections 2, 3, 4
and 6) are frozen and can be built against. Section 13 is the build order.
Phase 4b (fog of war) is deliberately deferred until 4a has proved the duel
mechanics; positions are public in 4a, which is honest, since the merged log
is public at settlement anyway._

This document specifies competitive 1v1 dungeon runs ("duels") on top of the
co-op machinery that already ships: the N-participant engine, the merged
action log, `sc`/`s` mutual consent, checkpoints and abandonment settles, and
the relay transport. It fixes the three things a duel needs that co-op does
not: **simultaneous action choice** (neither player may see the other's move
before choosing their own), **entropy neither player controls** (the shared
RNG stream is public, so an attacker who can read ahead would only ever swing
on a guaranteed hit), and **stakes** (something to win). Hidden positions (fog
of war between hostile players) are deliberately a later step; see section 11.

## 1. Definitions

- **Duel visit.** A visit opened with `{"v": {"dir": D, "mode": "duel",
  "stake": G}}` on a confirmed segment, `max_players` 2. (`v` takes the
  gate direction to walk through, not a coordinate: hosting is a gate-walk
  that waits, co-op section 8a. An earlier draft of this line said
  `{"x", "y"}`, which predates that rule.) `mode` defaults to
  `"coop"`, which is exactly today's behaviour; everything below applies only
  to `mode == "duel"`. The visit row records the mode and the stake, so
  hostility is a property of committed on-chain state, never of either
  player's claim (the PSI design in `STRATEGY_psi_fog_of_war.md` requires
  exactly this).
- **Participants, canonical order, active.** As in the co-op spec, section 1.
  The two participants are hostile for the whole visit; there is no
  ally-then-betray transition in Phase 4.
- **Round.** A duel advances in rounds like co-op (one action per active
  participant in canonical order, then one monster pass), but every round is
  preceded by a commit phase and a reveal phase (section 2). "Round t" means
  the t-th round, t = 0, 1, 2, ...

## 2. Round protocol: commit, reveal, apply

Each round has three steps. Steps 1 and 2 are exchanged over the transport;
step 3 is the engine.

1. **Commit.** Each participant i picks its action a_i and a 16-byte random
   salt s_i, and sends `commit_i = SHA-256("rog-duel-commit-v1\n" ||
   visitId || "\n" || t || "\n" || i || "\n" || canonical(a_i) || "\n" ||
   hex(s_i))` where `canonical(a_i)` is the co-op section 7 action line
   without the leading index (`move 1 0`, `wait`, ...).
2. **Reveal.** Once BOTH commits have arrived, each participant sends
   `(a_i, s_i)`. A reveal that does not hash to the commit on file is
   invalid, and the round cannot close; the revealer's client must never
   emit one (section 7 says what happens if a party stops revealing).
3. **Apply.** With both reveals in hand, the engine reseeds the round
   (section 3) and applies a_0 then a_1 (canonical order, skipping
   inactive participants), then `ProcessMonsterTurns()`, exactly as co-op.
   The order of application is fixed and public; what is hidden is only the
   choice, which is what matters.

Rules:

- A participant may not send its round-t commit before round t-1 has been
  applied on its own client (there is nothing to choose against otherwise),
  and may not send its reveal before it holds the other side's commit. Both
  clients enforce this; the log format (section 6) makes any violation
  visible to the replay.
- Waits are still self-authored, but the grace-window auto-wait of co-op
  section 2b applies to the COMMIT step only: if the opponent has committed
  and this player idles past the window, the client commits a wait. Reveals
  are always immediate once the other commit is in.
- An action that is invalid when its turn comes (opponent stepped into the
  tile first, monster died first) is replaced by a wait. This happens after
  reveal, on public data, identically on both clients. **The log still
  records the action that was committed to, not the substituted wait**: the
  commitment covers the choice, and a log carrying the wait instead would
  stop opening it (section 6). So the substitution is an engine rule, not a
  log rewrite, and it is the one place a duel diverges from co-op's "an
  invalid action fails the replay" -- in a duel a player may be committed
  to something the round has already overtaken, through no fault of theirs,
  which is exactly what simultaneity costs.
- Mid-round inactivity (death, exit) is handled as in co-op section 2: the
  dead participant simply has no further commits. If a participant dies
  during round t's application, its round t+1 commit (if already sent) is
  ignored by both clients and never enters the log.

### 2c. The tick: a commit deadline (non-consensus)

Co-op paces itself: a round opens when someone acts, and a partner who
idles past a grace window has their OWN client emit a wait (co-op section
2b). A duel cannot borrow that rule unchanged, because a round does not
open on an action any more -- it opens on a commit, and a commit is
invisible until it arrives. Two players each waiting to see movement would
wait forever.

So a duel runs on a **fixed tick**: a wall-clock period (client setting,
initially 3 seconds) that bounds the commit step. At the start of round t
both clients start the same timer; a player who has not chosen by the
deadline has their own client commit a **wait** for them, exactly the
self-authored wait of co-op section 2b. Reveals are not ticked -- a reveal
is due the moment both commits are in hand, and a client emits it
immediately.

The tick is **not part of consensus**, for the same reason co-op's pacing
is not: the log records rounds, never ticks. Nothing in the merged log, the
commitments, the reseed or the settlement says how long a round took, so
two clients whose clocks disagree produce a different *choice* (a wait
rather than the attack someone was still typing), never a different
*replay*. Clock skew costs latency, and at worst an unintended wait; it can
never cost correctness, and it can never be used to forge a round.

Three consequences worth stating:

- **The tick is a floor on round length, not a ceiling.** Both clients
  commit as soon as both players have chosen; the deadline only catches the
  slow case. A duel between two attentive players runs at the speed of two
  relay round trips (section 9), not at 3 seconds a round.
- **Neither client can shorten the other's tick.** The deadline governs
  only the local player's own commit, and a commit nobody sent simply is
  not in the log. There is no message that makes the opponent commit early,
  which is what keeps the tick out of the attack surface.
- **It is the prerequisite for a party larger than two.** With N > 2 the
  round cannot close until every participant has committed, so the
  "everyone waits for everyone" deadlock gets worse, not better, and the
  fixed tick is the only thing that bounds it. That is why the tick is
  built here rather than deferred with the rest of the N-party work
  (section 11).

Playtesting sets the number. It belongs in the client, alongside co-op's
grace window, and changing it needs no coordinated upgrade.

### 2d. Spawn spacing (Phase 5)

Co-op places participants by co-op section 2a: each on its anchor (the
mouth of its entry gate, or the first room's centre), and a later arrival
whose anchor is taken ring-scans outward from it, so two players who
walked in through the same gate start one tile apart. That is the point
of co-op. In a duel it means the fight starts in contact, a keystroke from
the gate that concedes it, and with nothing to hide from each other
(`STRATEGY_psi_fog_of_war.md` needs them apart first).

A duel keeps the anchor, so you still arrive where you walked in, but
spaces the participants out along the way in:

- Participant 0 is placed exactly as in co-op section 2a (and therefore
  exactly as a solo entrant).
- Participant i > 0 targets `DUEL_SPAWN_SPACING * i` walking steps from
  its own anchor, with `DUEL_SPAWN_SPACING = 8` (so 0, 8, 16, ...).
  Walking steps are a breadth-first search from the anchor over 8-connected
  in-bounds **floor** tiles (walls and gate tiles neither pass nor
  qualify), visiting each tile's neighbours with dy from -1 to 1 (outer)
  and dx from -1 to 1 (inner). The anchor is always the start, wall or not.
- Tiles are considered in the order the search dequeues them. A tile
  qualifies if it is floor and not taken by an earlier participant. The
  participant takes the first qualifying tile at exactly the target
  distance; if the anchor's area holds none that far, the first qualifying
  tile at the greatest distance it does hold. Only if nothing qualifies at
  all does placement fall back to the co-op section 2a rule.
- Draws no RNG and happens before monsters spawn, like 2a, so the
  monster cull (nothing within Manhattan 5 of any participant) applies
  around the spaced positions.

Participants who entered through different gates are already apart; the
rule applies to them unchanged (each counts from its own anchor), which
keeps it one rule rather than a same-gate special case. Co-op and solo
runs never take this path.

### 2e. Travel: one sealed choice covering several tiles (Phase 5)

With the duellists spaced apart (2d), closing the gap one tile per round
costs a round, two relay exchanges, per tile. `travel` is a single action
that covers up to eight tiles: "walk this way until something happens".
It is a game action like `move`, available in every mode (solo, co-op and
duel); in a duel it is committed and revealed like any other, so the
secrecy of the round is unchanged and the log still holds one entry per
participant per round.

- **Encoding.** JSON `{"type": "travel", "dx": <-1..1>, "dy": <-1..1>}`,
  not both zero; canonical body `travel <dx> <dy>` (so the co-op section 7
  line is `<i> travel <dx> <dy>` and the duel commitment covers that body);
  compact code `t<numpad digit>`, with the same digits as `m`.
- **Semantics.** Up to `TRAVEL_MAX_STEPS = 8` plain steps in direction
  (dx, dy). Before each step, the target tile must be walkable for the
  traveller exactly as for a move into an empty tile (in bounds, not wall,
  no living monster, no other active participant). If the FIRST step is
  not walkable the action is not applicable: co-op and solo fail the
  replay as for a blocked move, a duel applies it as a wait (section 2).
  A later unwalkable step simply ends the travel.
- **Stops.** After each step, the travel ends if the traveller is now
  standing on a ground item, or if something is **in view**: a living
  monster, or in a duel another active participant, at squared Euclidean
  distance at most `TRAVEL_VIEW_RADIUS^2 = 64` from the traveller, with
  line of sight from the traveller's tile to it (the engine's Bresenham
  `HasLineOfSight`, the same check monsters use, called with the
  traveller as the first point). An ally in co-op never stops a travel.
  Every condition is checked after a step, never before the first one: a
  travel always moves at least one tile, so with a monster already in
  view it is exactly a one-tile move.
- **No attack, no draw.** Travel never attacks (a first step into a
  monster or a participant is just blocked), draws no RNG, and the
  monsters do not act between its steps: the whole walk is one action,
  and the monster pass follows the round as usual.
- Gates need no stop rule of their own: they lie on the border, so the
  step after one is never walkable.

In a duel the stop on "the opponent comes into view" is what PSI (4b) will
later have to answer with a private set intersection query instead of
public positions; until then it is evaluated on public state like
everything else.

## 3. Entropy

The RNG stream stays a single `std::mt19937` seeded as today from
`HashSeed(seed + ":game:" + depth)`; dungeon generation, monster spawns and
item spawns are unchanged and public (the map must be generated before the
run). The change is one **reseed per round** before step 3:

```
roundSeed_t = HashSeed(hex(s_0) + ":" + hex(s_1) + ":" + t)
rng.seed(roundSeed_t)
```

with `s_i` the round-t salts revealed in section 2. Stated generally (the
form both engines implement): the salts of the round's ACTIVE participants,
in canonical order, each followed by `":"`, then the round number. With the
two active participants a duel always has, that is exactly the formula
above; the general form only matters because it must be written down
somewhere for the two engines to agree. Consequences:

- Neither player can predict any combat roll of round t when choosing its
  action: each knows its own salt only, and the other salt is committed but
  unrevealed. A player cannot bias the seed either, because the commitment
  binds the salt before the other salt is known.
- Reseeding discards the stream's previous state deliberately: the monster
  pass of round t also runs on `roundSeed_t`, so a player cannot read ahead
  into monster behaviour across rounds either.
- Both engines must call the reseed at exactly the same point (after both
  reveals, before the first action of the round) and nowhere else. This is
  the only new draw-affecting site; the co-op section 3 rules on draw
  discipline apply unchanged.
- Solo (`mode == "coop"`, N = 1 or 2) never reseeds, so all already-settled
  runs re-verify byte-identically.

Why not a VRF here either: a VRF would let one party produce unpredictable
randomness alone, but the duel needs randomness that NEITHER party can
predict or bias, and two-party commit-reveal is the minimal construction for
that. The PSI commit-reveal layer cited in `STRATEGY_psi_fog_of_war.md` uses
the same per-turn seed binding, so the two mechanisms compose later.

## 4. Combat between players

Moving into a tile occupied by a hostile participant is an attack (today it
is a blocked move; that stays true for `mode == "coop"`). A new
`PlayerAttackPlayer(attacker, defender, rng)` in `combat.cpp`, mirrored in
`combat.ts`, resolves it with the existing formulas composed in a fixed draw
order so that parity is mechanical:

1. **Miss** (attacker's roll, as against a monster): missChance =
   min(25%, def / (atk + def) * 40%) with atk = `PlayerAttackPower(attacker)`
   and def = `PlayerDefense(defender)`; one `uniform_int(1,100)` draw.
2. **Dodge** (defender's roll, as against a monster): dodgeChance =
   min(50, 5 + floor(defender.dexterity * 0.5)); one `uniform_int(1,100)`
   draw. A miss returns before the dodge roll is drawn (draw count matters).
3. **Variance**: `uniform_int(80,120)` percent of atk.
4. **Critical**: `uniform_int(1,100)` <= 5 + attacker.dexterity / 5 doubles
   to 150%.
5. **Damage**: max(1, floor(dmg) - def), applied to the defender's HP; death
   at HP <= 0 exactly as monsters kill players today (`PlayerDied`).

Damage dealt to players does NOT count towards the co-op damage pools
(section 8). There is no retaliation roll: the defender answers on its own
action. Potions, equip and unequip work as in co-op, per participant.

## 5. Stakes and outcomes

- **Escrow.** `stake` is an integer gold amount, 0 allowed (a friendly duel).
  Hosting deducts the host's stake into `visits.pot`. Stakes need not
  match: the host sets a floor, not a price. An optional `min_stake` on
  `v` (default: the host's own stake, so an older client gets matched
  stakes) is the least a challenger may put up, and may not exceed the
  host's stake, since asking the challenger to risk more than you do is
  the wrong way round. `j` may carry its own `stake` (default: match the
  host); it must be at least `min_stake` and affordable, or the join is
  rejected. Each participant's escrow is recorded in
  `visit_participants.stake` and the pot is the sum. Cancelling an open
  duel (`lv` by the host, or the open-visit timeout) refunds the pot to
  the host; a void refunds every participant exactly their own stake.
  Since the winner takes the pot, a challenger's prize is always exactly
  the host's stake, so `stake : min_stake` is the odds on offer.
- **Item stakes.** `v` and `j` may also carry `stake_items`, an array of
  the mover's own bag rowids (duel only, optional, so an older client
  simply stakes no items). Each row is worth `ItemDef.value` times its
  quantity, and a participant's stake for the floor is gold plus that
  worth: `min_stake` may not exceed the host's total, and a joiner's total
  must reach it. The rows are escrowed on the inventory row itself
  (`inventory.escrowed_visit`), and `ui`, `eq`, `uq` and `di` refuse an
  escrowed row. The winner receives every staked row, transferred BEFORE
  the run's own loot is banked, so it is found treasure and never won
  property that meets the full-bag drop path; a void or cancellation
  returns the exact rows to whoever staked them. The full bag is made
  impossible rather than resolved: `j` is refused unless both participants
  have room for the rows the other put up (a stackable item merging into
  an existing bag stack needs none). `listvisits` and `getvisitinfo`
  expose the escrowed rows as `staked_items`, an array of
  `{item_id, quantity, worth}` (no rowids), so a challenger can see what
  is in the pot and how many bag rows winning it would need. Tracked in
  `docs/PVP_item_staking_checklist.md`; the frontend stake picker for
  host and join shipped on 2026-09-26.
- **Winner.** The duel ends when at most one participant is active. The last
  active participant is the winner and is banked as **survived at their
  current HP without needing a gate**: the arena is the fight, not the exit.
  Reaching a gate and exiting is a **concession**: the exiter loses the duel
  (banked as not survived, section 5a) and the opponent wins on the spot.
  If both are dead after a monster pass (a monster kills the second player
  in the same pass), the one who died LATER in the pass wins; the engine
  records death order, so this is deterministic.
- **Settlement of the pot.** The winner receives the whole pot. A protocol
  rake is a tunable at the settlement layer (0 in Phase 4a); like the co-op
  pool split it is outside the replay, so it can change by coordinated
  upgrade without breaking already-settled duels. The rake is charged in
  gold and never taken from an item: raising it above 0 requires a check
  at `j` that the pot's gold covers it, and a `static_assert` on
  `DUEL_RAKE_PERCENT` fails the build until that check exists.
- **XP.** The winner gains `DUEL_XP_BASE * loserLevel` XP (tunable, initial
  value 20) at the settlement layer, in addition to any monster XP under
  section 8. The loser gains nothing from the duel itself.

### 5a. Loser's penalty

The loser takes the ordinary death outcome (`BankPlayerSettlement` with
survived = false: half HP respawn, knock-back, 25% of carried gold) computed
AFTER the stake has left their balance, so a duel never costs more than the
stake plus the usual death tax. Loot picked up during the duel is discarded
for the loser (as any death) and kept by the winner (as any survived run).

## 6. Merged log and consent hash

The merged log gains two entry kinds, so that the replay can verify the
commit-reveal itself. Per round, in this order:

```
{ "i": 0, "type": "commit", "h": "<64 hex>" }
{ "i": 1, "type": "commit", "h": "<64 hex>" }
{ "i": 0, "type": "reveal", "s": "<32 hex>" }
{ "i": 1, "type": "reveal", "s": "<32 hex>" }
{ "i": 0, "type": "move", "dx": 1, "dy": 0 }      # the revealed actions,
{ "i": 1, "type": "wait" }                         # canonical order
```

Canonical hash lines (co-op section 7 encoding) are `<i> commit <h>` and
`<i> reveal <s>`; the action lines are unchanged. Compact encoding (see
`STRATEGY_action_proofs.md`) gains `c<h>` and `r<s>`.

Replay rules, enforced by the engine in duel mode so no separate checker is
needed:

- Round structure per round: exactly one commit per active participant,
  then one reveal per active participant, then the actions. Anything else
  fails the replay.
- Each reveal must satisfy `commit == SHA-256(...)` of section 2 over the
  action that follows for that participant. A mismatch fails the replay.
- The reseed of section 3 happens between the last reveal and the first
  action.

Because the log is consented to by both parties (`sc`), a participant can
never claim the other committed to something else: the commit is in the log
the other side signed off on. Checkpoints (co-op section 11) are only ever
taken at round boundaries (after a full apply), which the log format makes
unambiguous.

## 7. Settlement, refusal to reveal, abandonment

- **Normal end.** Same as co-op section 7: the non-submitter sends `sc` over
  the whole log, the submitter sends `s`. Claims per participant gain
  `"duel": "won" | "lost"`; the GSP recomputes the winner from the replay
  and rejects mismatches like any other claim.
- **Refusing to reveal.** A player who sees the opponent's reveal and dislikes
  the resulting round can only stall: its own reveal is due and the round
  cannot close without it. Stalling looks exactly like vanishing, and the
  co-op section 11 machinery resolves it: the staller's last checkpoint goes
  stale, the opponent settles from that checkpoint with the staller marked
  absent, and an absent participant in a duel is the loser (section
  5). The unrevealed round is simply not in the settled log. Note the one
  difference from co-op here: an absent duellist has already lost, so there
  is nothing left to play out, and a duel's `solo_from` settle carries
  **no solo suffix at all** -- `solo_from` must equal the log length. (Co-op
  needs the suffix because the survivor still has to reach a gate; a duel
  winner does not, section 5.) So a stall costs
  the stake. The window `ABANDON_WINDOW_BLOCKS` therefore bounds how long a
  duel can be held hostage; it should stay short for duels (the same 20
  blocks, or a duel-specific constant). A joiner who never plays at all is
  covered the same way: activation records a length-0 confirm for every
  participant (co-op section 11), so they go stale from action 0 instead of
  freezing the pot until `DUEL_ABANDON_TIMEOUT`.
- **Both vanish.** Whoever returns first continues alone and wins; if neither
  returns, the visit stays active (as co-op) and the pot is locked. A duel
  open-ended timeout that refunds both is an open question (section 12).

## 8. Monsters, items, rewards

The segment is played as-is: monsters, ground items and drops are exactly as
in co-op, and monsters treat both duelists as targets (they are "active
participants" to the AI). Kill XP and kill gold accrue to the co-op pools and
are split by damage dealt TO MONSTERS at settlement (co-op section 5a);
damage dealt to the other player is tracked separately and does not enter
the pools. Ground items are raced as in co-op. This keeps the arena lively
and reuses every existing rule; a "clean arena" variant with no monsters is a
one-line spawn switch if playtesting wants it.

## 9. Transport and frontend

- Transport: the relay carries two new message kinds, `commit` and
  `reveal`, alongside `action`; per-participant ordinals as today. Nothing
  server-side changes: the relay stays a dumb, claim-token-checked pipe.
- Runner: `DuelRunner` (or a mode of `CoopRunner`) implements the three-step
  round of section 2, including the commit-step auto-wait, the invalid-action
  substitution after reveal, and the log entries of section 6. It never
  reveals before holding the opponent's commit, and never commits round t+1
  before applying round t.
- UI: the host chooses mode and stake; the joiner sees both before joining
  and must cover the stake. In the arena both HP bars are shown, bumping the
  opponent attacks, and Enter on a gate is labelled "concede". The sidebar
  shows the round phase ("choose", "waiting for opponent", "revealing").
- Latency: a round costs two relay round trips instead of one. On the proxy
  relay (about 300 ms poll) that is roughly a second per round, which is
  acceptable for a turn-based duel; the WebRTC transport in the backlog is
  the fix if it is not.

## 10. Backward compatibility and parity gates

- `mode == "coop"` (the default, and every existing visit) takes none of the
  new paths: no reseed, no player-vs-player attack, no commit/reveal entries.
  All existing parity vectors (solo equip, co-op run, absent partner,
  compact fixture) must stay byte-identical.
- New cross-language vectors before merge: a scripted duel with pinned salts
  (so the commits are pinned too), covering at least one player-vs-player
  hit, one miss, one dodge, one critical, a concession, and a win by death;
  plus a refusal-to-reveal abandonment settle. Same PARITY-line discipline
  as `tests/coop_parity_tests.cpp`.
- The compact encoding and the settle-hash vectors gain the two new entry
  kinds.

## 11. Phasing

- **4a (this document).** Duels with public positions: both players see the
  whole shared state, as the merged log is public anyway. Stakes, commit-
  reveal actions and entropy, concession, abandonment.
- **4b.** Fog of war between the duelists using the PSI protocol of
  `STRATEGY_psi_fog_of_war.md`: positions hidden, "in sight" queries per
  round, PSI transcripts riding in the channel log, GSP-side audit on
  dispute. Requires the true state-channel work (Phase 3) or at least
  signed per-turn transcripts, so it is sequenced after 4a.
- **Later.** Party-vs-party and free-for-all brawls (N-party commit-reveal
  is a straightforward extension of section 2, but the stake and outcome
  rules are not), and PvP inside the overworld (a different game).

## 12. Decisions (was: open questions)

All settled 2026-09-15. Recorded with the reasoning so a later change is a
deliberate one rather than a rediscovery.

1. **Simultaneous, not alternating initiative.** Section 2 keeps
   commit-reveal simultaneity. It costs an extra relay round trip per round,
   but it solves hidden choice and unpredictable entropy with one mechanism,
   whereas alternating initiative leaks the first mover's action every round
   and *still* needs commit-reveal for the entropy. If playtesting finds the
   latency intolerable, alternating initiative is the fallback, and it is a
   transport-layer change rather than a consensus one.
2. **Gold-only stakes in 4a.** Item stakes (anteing gear) need the escrow to
   move inventory rows and to survive a disputed settlement; deferred.
3. **Constants.** `DUEL_XP_BASE` = 20, rake = 0, `DUEL_ABANDON_TIMEOUT` =
   1000 blocks. All are settlement-layer values outside the replay, so they
   can be retuned by coordinated upgrade without breaking already-settled
   duels. No level-gap scaling in 4a.

   The **rake is burned**, not collected. It is subtracted from the pot and
   paid to nobody, exactly as the death tax already destroys a quarter of a
   dead player's gold. A treasury would need an owner and a policy on who
   may spend it, which is a governance question this game has not answered;
   routing the rake somewhere is a later coordinated upgrade.

   **`DUEL_ABANDON_TIMEOUT` is 1000 blocks of SILENCE**, measured from the
   latest checkpoint on the visit rather than from when the duel started
   (see decision 5). The asymmetry sets the value: refunding too early
   converts a legitimate win into a draw, because whoever returns first is
   entitled to continue alone and win (section 7), whereas refunding too
   late only leaves gold locked a while longer. Measured from silence, no
   live duel can trip it however long it runs, so there is no reason to
   inflate it further.
4. **No level matching.** The stake is the only matchmaking signal; the
   lobby shows the host's level and the joiner decides.
5. **A locked pot is refunded.** If a duel goes unsettled past
   `DUEL_ABANDON_TIMEOUT` with neither side able to settle, both stakes are
   returned and the duel is void. Co-op's "stays active forever" rule is
   tolerable when nothing is at stake; with money in escrow it is not.
   Note this is the one place a duel needs a timeout that co-op does not.

   The timeout counts **silence, not age**: it runs from the latest
   checkpoint (`settle_confirms`) on the visit, falling back to the start
   height only when no participant has ever checkpointed. "Neither side
   able to settle" is a statement about liveness, so a long duel whose
   players keep checkpointing must never be voided out from under them.
   Note the ordinary remedy for ONE missing player is not this timeout at
   all: the opponent waits `ABANDON_WINDOW_BLOCKS` and settles
   unilaterally, winning (section 7). This fires only when BOTH are gone.
6. **Monsters stay in the arena** (section 8). Revisit after playtesting; a
   clean arena is a one-line spawn switch if it turns out to be better.
7. **Exit through a gate is a concession** (section 5). The conceder loses
   the stake and is banked as not survived, so "survived" keeps meaning the
   same thing it does everywhere else in the game.

## 13. Build order

Roughly the size of co-op Phase 1. Each step is independently testable, and
the parity vectors gate the consensus-critical ones.

1. **Schema.** `visits.mode` ("coop" | "duel", default "coop"),
   `visits.stake`, `visits.pot`. A duel outcome on `visit_results`.
2. **Moves.** `v` accepts `mode` and `stake`, deducting the host's stake into
   the pot; `j` must match the stake and be affordable; `lv` and the
   open-visit timeout refund. Claims gain `"duel": "won" | "lost"`. Every
   existing co-op path must be untouched when `mode` is absent.
3. **Engine, both sides byte-identical.** `PlayerAttackPlayer` in
   `combat.cpp` / `combat.ts` with the section 4 draw order; the section 3
   per-round reseed; the section 6 commit and reveal log entries and their
   replay rules; death ordering within a monster pass, for the both-died
   case in section 5.
4. **Parity vectors** before anything is wired up: a scripted duel with
   pinned salts covering a player-vs-player hit, miss, dodge and critical,
   a concession, and a win by death; plus the new entry kinds in the
   settle-hash and compact-encoding vectors.
5. **Settlement.** Winner takes the pot, `DUEL_XP_BASE * loserLevel` XP, the
   loser's ordinary death penalty computed after the stake has left, and
   refusal-to-reveal resolved through the existing abandonment machinery
   (an absent duellist is the loser).
6. **Transport.** `commit` and `reveal` message kinds alongside `action` in
   `CoopTransport` and the devnet relay. The relay stays a dumb pipe.
7. **Runner.** The three-step round with the section 2c tick deadline, the
   invalid-action substitution after reveal, and the log entries. Either a
   `DuelRunner` or a mode of `CoopRunner`; prefer the latter if the shared
   parts stay legible.
8. **UI.** Mode and stake in the lobby, both HP bars in the arena, bump to
   attack, Enter on a gate labelled "concede", and the round phase shown
   ("choose", "waiting", "revealing").
9. **End to end.** A two-browser duel in the Playwright suite, mirroring
   `coop.mjs`: both scenarios being a fought-out duel and a stall resolved by
   abandonment.

Work on a branch (`pvp-duels`), merged to `main` only when a duel is
playable end to end, exactly as `coop-engine` was.
