# SPEC: 2-player co-op determinism and settlement (Phase 0)

_Status: adopted and implemented end to end (Phases 1 and 2). Backend merged
to `main` from the `coop-engine` branch (engine, settlement, reward pools;
317 tests in the suite today, duels included); frontend mirror
(`session.ts`, `settle.ts`), transport (`net/coop.ts` with the devnet proxy
relay as the first `CoopTransport`), lobby and settle UI.
The section 9 parity fixtures are pinned on both sides
(`tests/coop_parity_tests.cpp` here, `npm test` in the frontend) and a
two-browser Playwright run (`npm run coop`) settles a real co-op visit on the
devnet. Updated 2026-09-09._

This is the normative specification for multiplayer (initially 2-player co-op)
dungeon runs. It fixes, before any code is written, the two things that cannot
be changed later without breaking consensus: the canonical turn and RNG order,
and the merged action log plus the mutual-consent settlement flow. Both the C++
engine (`dungeongame.cpp`) and the TypeScript engine (frontend
`src/game/session.ts`) MUST implement this byte-for-byte; the parity fixtures
are the gate.

Scope: the happy path of Phase 1 in the multiplayer plan (both players finish
and settle). Disputes, abandonment recovery, PvP, and true state channels are
out of scope here and noted at the end. Section 11 adds abandonment recovery
(Phase 2, implemented); section 12 replaces the co-op lobby with joining a
run already in progress (Phase 5, designed but not built) and supersedes the
"hosting waits" half of section 8a.

## 1. Definitions

- **Participants.** The players recorded in `visit_participants` for the
  visit. Participant count N is fixed at activation (join auto-activates the
  visit at `segments.max_players`; Phase 1 uses N = 2).
- **Canonical participant order.** Participants sorted by name in ascending
  byte order (plain `<` on the raw UTF-8 bytes, no locale). The participant
  index `i` (0-based) is a player's rank in that order. This matches the
  `ORDER BY name` convention the GSP already relies on; no second ordering
  convention may be introduced.
- **Active participant.** A participant who is neither dead nor exited. Only
  active participants take turns.

## 2. Round structure

The engine advances in **rounds**. One round is:

1. For each participant `i = 0 .. N-1` in canonical order, skipping
   non-active participants: apply exactly one action by participant `i`.
2. After the last active participant's action, run `ProcessMonsterTurns()`
   exactly once (monsters iterate in monster-vector order, as today).

Rules:

- An action that the engine rejects as invalid (blocked move, empty pickup,
  unknown item) invalidates the whole replay, exactly as in the solo path.
  Clients must never emit invalid actions.
- A participant who dies or exits mid-round is skipped for the rest of the
  run, including later in the same round.
- The run ends when no active participants remain. `survived` is per
  participant: true iff that participant exited through a gate.
- **N = 1 degenerates to today's solo loop** (player acts, monsters act).
  This is a hard requirement, not a happy accident: the solo replay of every
  already-settled move on existing chains must remain byte-identical after
  the refactor (see section 9).

Turn pacing (how long a client waits for the partner's action before nudging
them, auto-waiting, etc.) is a transport concern and is NOT part of consensus.
Whatever the clients do in real time, the log they settle must satisfy the
round structure above.

### 2b. Real-time pacing and transport (non-consensus)

The round structure is its own synchronizer, so no sequencer of any kind
is required or assumed:

- A round needs exactly one action from each active participant, and the
  order within the round is fixed by canonical index. Each peer
  contributes only its own action; the round closes when all have
  arrived, over whatever message path connects the players.
- **Waits are self-authored only.** If the partner has acted and this
  player idles past a grace window (client setting, roughly 500-800 ms),
  the player's OWN client emits their wait. No relay, server, or peer
  ever writes an action for someone else; a log containing an action its
  participant never sent simply will not be confirmed by them.
- When every participant is idle, no round opens: the world freezes
  (turn-based at rest). The game therefore advances at the pace of the
  faster player, floored by the grace window, and near-real-time feel
  falls out without touching the engine.
- The transport is a dumb pipe behind a pluggable client interface
  (mirroring the existing MoveTransport pattern): a message relay in the
  devnet proxy for the hosted sandbox, WebRTC for direct peer-to-peer,
  and the Xaya gamechannel broadcast when the true state-channel path
  (Phase 3) lands. The merged-log protocol is transport-agnostic, and
  this round structure is exactly the turn logic the gamechannel
  BoardRules will enforce then.
- **Sparse waits:** because rounds only open when someone acts, idle
  periods generate no waits at all; waits appear at most one per round
  while exactly one player is active. Remaining wait volume is a wire
  encoding matter for the compact-calldata work (a run-length "skip"
  record may canonically expand to waits before hashing); the canonical
  hash lines are unaffected.

### 2a. Spawn placement

Participants are placed in canonical order, before monsters spawn, drawing
no RNG:

- Each participant has an anchor tile: one tile inward from their entry
  gate if they have an entry gate direction, otherwise the first room's
  centre (or the grid centre if there are no rooms). Both are the
  unchanged solo behaviour, including the deliberate absence of a wall
  check on the gate mouth.
- The first participant to claim an anchor takes it. A later participant
  whose anchor is already occupied (two participants who walked in through
  the SAME gate, or two centre spawns) scans outward from that anchor in a
  deterministic ring order: radius r = 1, 2, ..., iterating dy from -r to
  r (outer) and dx from -r to r (inner), considering only tiles with
  Chebyshev distance exactly r; the first in-bounds non-wall tile not taken
  by an earlier participant wins.

## 3. RNG discipline

- One shared `std::mt19937` stream for the whole run, seeded exactly as
  today: `HashSeed(seed + ":game:" + depth)` (FNV-1a, cross-language).
  There are no per-player streams.
- Draw order is fully determined by section 2: draws occur inside the
  applied actions (combat rolls) in canonical action order, then inside
  `ProcessMonsterTurns` in monster-vector order.
- No new draw call sites may be added to one engine without the identical
  site in the other. Any conditional that gates a draw must use identical
  conditions in both languages.
- **Why not a VRF.** This stream is consensus machinery: it must be fully
  determined by public data or replay verification is impossible. A VRF only
  changes how a seed is derived and when it becomes known; the seed is
  necessarily public before the run starts (the client must generate the
  dungeon), so in-run lookahead survives any seed scheme. VRFs belong at
  other layers: private loot (see `VRF_PRIVATE_LOOT_INTEGRATION.md`, a
  parallel layer that deliberately never enters the replay path) and,
  eventually, per-turn commit-reveal entropy for PvP inside real state
  channels (Phase 4).

## 4. Monster AI with N players

Replaces the single-target logic minimally:

- **Awareness.** A monster becomes aware when ANY active participant is
  within `detectionRange` Manhattan distance with line of sight. Awareness
  checks iterate participants in canonical order and stop at the first hit
  (the early-out matters: a LOS check that draws no RNG today must not
  change how many checks run in either engine; LOS is deterministic, so
  early-out is safe).
- **Target selection.** An aware monster targets the nearest active
  participant by Manhattan distance; ties break to the lower participant
  index. Target is recomputed every `MonsterAct`, not cached.
- Unaware wander behaviour (25% move roll) is unchanged; the "don't step on
  the player" check becomes "don't step on any participant".

## 5. Player interaction rules

- **Collision.** Participants block each other: `IsWalkable` excludes tiles
  occupied by any other participant, same as monsters. No stacking, no
  swapping.
- **Ground items.** First pickup wins; a later `pickup` on an emptied tile
  is an invalid action. Determined entirely by canonical action order.
  This covers pre-placed segment loot AND monster item/potion drops, which
  stay on the floor (indivisible, and mid-fight potion grabs are real
  tactics). Racing for them is accepted.
- **Kill rewards are pro-rata by damage, per run.** The engine tracks, per
  participant, total damage dealt to monsters (capped at the target's
  remaining HP, so overkill does not inflate contribution). Kill XP
  accrues to a run-level XP pool; with more than one participant, monster
  GOLD drops skip the floor and accrue to a run-level kill-gold pool
  (solo keeps floor drops: solo replay must stay byte-identical, so this
  branch is an explicit N > 1 carve-out). At settlement the pools are
  split pro-rata by damage share (section 5a). The engine still accrues
  per-kill XP to the killer's own counter, which is what SOLO claims
  verify against; multiplayer claims verify against the pool split
  instead.
- **Kill count** (the stat) still goes to the finishing blow: it is a
  scoreboard, not a reward.
- **Inventory.** Entry inventory, potions, equip and unequip are per
  participant, mechanically identical to solo, applied to the acting
  player only.
- **Death.** A dead participant stops acting; monsters ignore them; the run
  continues for the rest. Per-player death consequences (knock-back, gold
  penalty) apply at settlement exactly as solo.

### 5a. Pool split (settlement layer)

The split runs in the GSP at settlement time and in the client when it
computes its claims; it is NOT part of the dungeon engine or the replay,
so it can be rebalanced later by coordinated upgrade without breaking
replay of already-settled runs. It must still be exact integer math:

- `share_i = floor(pool * damage_i / totalDamage)` for each participant in
  canonical order; the leftover units go one each to the largest
  remainders (`pool * damage_i mod totalDamage`), ties to the lower
  canonical index. `totalDamage == 0` means empty pools; everyone gets 0.
- Multiplayer claim fields: `xp` = the participant's XP-pool share;
  `gold` = their raced pickups plus their kill-gold-pool share. A single
  damage dealer therefore takes both pools whole.
- The live HUD can only show a PROJECTED share mid-run; the number
  finalizes at settlement.
- A designed follow-up (not Phase 1): value-based equalization of item
  drops, compensating unlucky pickups from pooled gold using a per-item
  gold valuation. Banking-layer, tunable.

## 6. Merged action log (wire format)

The settlement carries ONE flat array of action objects in execution order.
Each entry is the existing solo action object plus the acting participant's
index:

```json
{ "i": 0, "type": "move", "dx": 1, "dy": 0 }
{ "i": 1, "type": "use", "item": "potion_small" }
```

- `i` is the canonical participant index (section 1). All other fields are
  exactly the solo encoding (`move`, `pickup`, `use`, `gate`, `wait`,
  `equip`, `unequip`, and since Phase 5 `travel` with `dx`/`dy`, see
  `SPEC_multiplayer_pvp.md` section 2e).
- The whole array may instead be the compact string of
  `STRATEGY_action_proofs.md` (entries `<i>:<code>...`, run-length `*n`);
  the GSP expands it before hashing or replaying, so the canonical lines
  of section 7 are unchanged.
- The GSP does not validate interleaving with a separate checker: the replay
  engine tracks whose turn it is under section 2, and an action whose `i`
  is not the expected participant fails the replay. The structure is
  enforced by the engine itself.

## 7. Settlement: mutual consent without wallets

Neither participant may be able to forge or reorder the other's actions. We
get real authentication from the chain itself, because every Xaya move is
already name-authenticated; no extra cryptography is needed, and the design
survives the later wallet migration unchanged (the wallet only changes how
the move is signed, not this flow).

Two-move commit, confirm first:

1. **Confirm** (small move, `sc`): every participant except the eventual
   submitter sends `{"sc": {"id": <visitId>, "h": "<hex log hash>"}}`.
2. **Settle** (`s`, extended): one participant submits
   `{"s": {"id", "results", "actions"}}` where `actions` is the merged log.
   Any participant may be the submitter. The settle executes only if every
   OTHER participant has a confirm on file whose hash matches the submitted
   log; otherwise it is rejected and can be resubmitted once the confirms
   are in a block. A confirm stays valid while the visit is active (the
   log it names cannot change meaning underneath it) and the rows are
   cleared on settlement.

**The hash** covers the visit id and the action log only, not the results:
claims are recomputed from the replay anyway, so consenting to the exact
action sequence is what matters. To avoid depending on any JSON library's
serialization, the hash input is a plain line encoding, SHA-256 hex over:

```
rog-settle-v1\n
<visitId>\n
<one line per action: "<i> <type>[ <args>]\n">
```

with wire type names and space-separated arguments (`0 move 1 0`,
`1 use health_potion`, `0 equip 5 weapon`, `1 unequip 5`, `0 pickup`,
`0 gate`, `1 wait`). Item ids and slots contain no spaces, so the encoding
is unambiguous. Implementations live in `moveprocessor.cpp`
(`SettleLogHash`) and must be mirrored byte-for-byte in the frontend.

`ProcessSettle` then performs a full multi-party replay over the shared
engine and verifies EVERY participant's claimed results against it before
banking anything, all-or-nothing; the results array must cover exactly the
participant set. The old trust-the-client settle behaviour is gone.

## 8. Segment rules for Phase 1 co-op

- Co-op visits (`v`, `j`) are restricted to **confirmed** segments. The
  provisional-segment confirmation flow (discoverer must complete a run)
  stays solo-only in Phase 1, which sidesteps the question of who confirms
  a segment in a group run.
- Per-participant settlement effects (rewards, death knock-back, position
  update) reuse the existing solo banking code path per player.

### 8a. Meeting: adjacency and entry gates

Nobody teleports into a co-op run. A party is formed by two players
walking into the same segment through their own gates, from wherever each
of them is standing:

- **Hosting is a gate-walk that waits.** `{"v": {"dir": D}}` opens a visit
  on `Neighbour(hostSegment, D)`, the cell on the other side of the host's
  own gate `D`. From inside a run the move must carry a `settlement` for
  that run, validated exactly as `gw` validates one (a survived exit whose
  replayed exit gate is `D`); it settles the run and leaves the host
  standing at their segment with the door open. Out of a run (the hub, or a
  segment they are standing in after an earlier run) there is nothing to
  settle and a `settlement` is refused.
- **Joining is the same move.** `{"j": {"id": N, "dir": D}}` requires
  `Neighbour(joinerSegment, D)` to be exactly the visit's segment, so a
  joiner has to be adjacent to it with a gate that opens onto it. The
  settlement rules are the host's.
- **Runs are instances, not territory.** A segment holding an open or
  active visit is not closed to anyone: two parties, or a party and any
  number of soloists, can run the same confirmed segment at once, each in
  their own replayed instance. (The frontier is the exception, and it is
  the discoverer's, as it already was.)
- **Each participant has their own entry gate.** A participant who travels
  `D` comes in through the target's `OppositeDirection(D)` gate and spawns
  there, so a party that converges from different sides starts apart and
  has to find each other. `visit_participants.entry_direction` records it,
  the replay feeds it to `PlayerSetup.entryDir`, and two participants who
  entered through the SAME gate are separated by the section 2a ring scan
  (the first takes the mouth, later ones scan outward from it).
- **Exit keeps the traversal invariant.** A survivor is left standing on
  the far side of the gate they walked out of, out of any run, and the
  gate link is recorded on the map. If that cell is unexplored or another
  player's provisional claim, the frontier stays solo, so they are left
  standing in the segment they just cleared instead.

## 9. Backward compatibility (hard requirements)

- The `DungeonGame` refactor to N players must leave N = 1 behaviour
  byte-identical: same RNG draws, same outcomes, same logs. Existing solo
  settlements on any running chain re-verify through this same class, so
  this is consensus, not courtesy.
- Gate: before merging the refactor, replay the existing solo parity
  fixtures and a corpus of real settled runs from a devnet chain; all must
  produce identical results pre- and post-refactor.
- New cross-language parity fixtures: at minimum one full 2-player co-op
  run (fixed seed, scripted merged log) asserting identical final state,
  loot, XP, HP, and log acceptance in C++ and TS.

## 10. Out of scope here (later phases)

- **Abandonment and disputes**: see section 11 (Phase 2, implemented).
- **Calldata size**: the compact string encoding of section 8 (shipped
  with Phase 2, `STRATEGY_action_proofs.md` option A) cuts a merged log to
  about a quarter of its JSON size; a hash-commitment settlement with a
  dispute window (option B) stays open for a public chain.
- **True state channels and the WASM client** (Phase 3), **PvP** (Phase 4).

## 11. Abandonment: checkpoints and solo continuation (Phase 2)

Section 7 needs every other participant's confirm on the final log, so a
partner who vanishes mid-run would leave the survivor unable to settle at
all (co-op visits on confirmed segments never time out: a timeout must not
move a player). Phase 2 lets a survivor bank the run up to the last state
the partner consented to, then finish it alone, without opening a way to
cut a live partner out.

- **Checkpoint confirms.** `sc` carries `n`, the number of merged-log
  actions the hash covers: `{"sc": {"id", "h", "n"}}` with `h` the section
  7 hash over exactly the first `n` entries. Clients send one periodically
  during the run (every few rounds, plus a heartbeat every so often while
  idle) and one for the whole log at the end. The GSP keeps the latest
  confirm per participant with its `n` and block height; a confirm whose
  `n` is shorter than the one on file is refused, so nobody can roll their
  own consent back. A normal settle requires every other participant's
  confirm to match the whole submitted log (`n` equal to its length).
  When a visit activates, the GSP records an opening confirm at `n` = 0
  (the hash of the empty log, at the activation height) for every
  participant, so a participant who joins and never runs a client still
  goes stale and can be abandoned from action 0, rather than leaving no
  confirm on file at all. A client's own first confirm is a harmless
  duplicate of it.
- **Staleness window.** `ABANDON_WINDOW_BLOCKS` (20). A participant may
  settle unilaterally only when every other participant's latest confirm
  is at least that many blocks old. A live partner keeps checkpointing,
  so a stale one is gone; there is no separate dispute move. This is the
  cheap form of the challenge period a real state channel has (Phase 3).
- **Prefix plus solo suffix.** `{"s": {"id", "results", "actions",
  "solo_from": n}}`: `actions[0, n)` must hash to every other
  participant's (stale) confirm with that exact `n`; `actions[n, ...)`
  may contain only the submitter's own actions. The GSP replays the
  prefix, marks every other participant **absent**, then replays the
  suffix and verifies every participant's claims as usual.
- **Absent participants** (engine, both sides byte-identical): an absent
  participant is inactive from that point on (monsters ignore them, they
  block nothing, they take no turns) and is banked as not having exited:
  the normal death penalty, same as a solo abandonment. If it was their
  turn, the turn passes exactly as if they had been skipped; if they were
  the last active participant of the round, the monsters act. Marking
  absent logs nothing; the split point is `solo_from`.
- **Survivor still has to survive.** The suffix must end with the
  survivor exiting through a gate for `survived`; a colluding pair cannot
  bank a run by having one side vanish at a convenient moment.
- **Client flow.** After the window the survivor's client offers "continue
  alone": it rebuilds the state at the checkpoint (replaying exactly the
  first `n` actions and discarding anything later, including its own),
  marks the partner absent, plays on solo, and settles with `solo_from`.

## 12. Join in progress (Phase 5)

_Status: implemented on branch `claude/project-thread-19iycq` in both repos
(December 2026), `RULES_VERSION` 4. Three details settled while building it
are written into the bullets below: late joiners sort last, a joiner the log
never reaches is released, and the joiner's opening confirm only allows
abandonment._

Section 8a made hosting "a gate-walk that waits": the host settles their
current run, opens a visit, and then stands outside any dungeon until
somebody joins. Play showed why that is the wrong trade. The host gives up a
live run for an empty lobby, the view drops to the world map with nothing
happening, and if nobody comes the wait simply expires. The cost of offering
company should not be the run you were already enjoying.

Phase 5 removes the lobby for co-op. A co-op visit is **active from the
host's first step**, the host plays it as a normal run, and a neighbour may
walk in at any point. A run nobody joins is a solo run: no penalty, no
refund, no timeout, nothing to clean up. Nobody teleports, and the joiner
does their own walking exactly as in section 8a.

- **Hosting no longer waits.** `{"v": {"dir": D}}` on a co-op visit creates
  it with `status = 'active'` and the host as its only participant. The
  settlement rules of section 8a are unchanged: from inside a run the move
  carries that run's `settlement`, out of a run it must not. The open-then-
  activate-when-full path stays, but only for duels.
- **Joining an active visit.** `{"j": {"id": N, "dir": D}}` is accepted
  against an `active` co-op visit as well as an `open` one, with the same
  adjacency requirement (`Neighbour(joinerSegment, D)` must be exactly the
  visit's segment), the same `max_players` cap, and the same settlement
  rules. A duel still requires `open`: its escrow and its per-round reseed
  both assume both parties are present from round zero, and someone
  wandering into a staked fight halfway through is a different game.
- **The join index is pinned to the host's next checkpoint.** This is the
  one genuinely hard part and it is normative. The host's action log is
  off-chain and has no block boundaries in it, so "the joiner arrived now"
  has no shared meaning: the chain sees `j` land in block B but cannot know
  whether the host had taken 40 actions or 60 by then, and the replay must
  insert the joiner at one exact index or the clients diverge. The section
  11 checkpoints are the only shared clock, because each `sc` puts a prefix
  length and a block height on chain. Therefore: **a participant who joins
  an active visit enters the run at the prefix length `n` of the host's
  first `sc` at or after block B.** `visit_participants.joined_at_action`
  holds it, written as `-1` (pending) by the join and resolved by that
  confirm. Both clients compute it identically and the GSP verifies it from
  a confirm it already holds.
  - Pinning to the host's *last* checkpoint instead would discard up to
    `COOP_CHECKPOINT_ACTIONS` of their play, which is not acceptable.
  - Letting the settling client declare the index is only verifiable as a
    window between two checkpoints, which hands the host a small choice
    over when their partner materialises. There is no reason to accept
    that when the next checkpoint costs nothing.
  - **Clients MUST checkpoint immediately on seeing a join land** rather
    than waiting for the regular interval. That is a client policy, not
    consensus (any `sc` is valid), but without it a joiner waits out the
    heartbeat instead of appearing as they step through the door.
- **Pending participants** (engine, both sides byte-identical). A
  participant whose `joined_at_action` is greater than the current log
  position is **pending**: `IsActive` is false, so monsters ignore them,
  they block nothing, they take no turns, and the round is one action
  shorter. At exactly that index, before the entry there is consumed, the
  replay activates them: the pending flag clears and `PlacePlayer` runs
  with their `entry_direction`, using the section 2a ring scan, so a joiner
  arriving at a gate the host happens to be standing on is separated the
  same way two simultaneous entrants are. Rounds go from one action to two
  by themselves, because the turn cycle already skips inactive
  participants. Activating logs nothing: the split point is
  `joined_at_action`, exactly as section 11's is `solo_from`. Two details,
  as built: the late ring scan treats every active participant AND every
  living monster as occupied (a joiner never lands on a monster), and
  activation does not move the turn pointer, so the joiner first acts the
  next time the cycle reaches their index.
- **Canonical order, amended.** Participants are ordered by
  `joined_at_action`, then by name, rather than by name alone. A late
  joiner therefore always sorts after everyone already present, so their
  arrival never renumbers an actor index that a checkpoint has already
  hashed. Everyone present from the start has index 0, so a run without a
  late joiner orders exactly as before.
- **A joiner the log never reaches.** If the run settles before reaching a
  joiner's index (or before the host ever checkpoints), the joiner never
  entered: they get no result, no reward and no penalty, their row is
  deleted, and they are free. A pending joiner may also `l` the visit.
- **The joiner's consent.** Resolving the join also records a confirm for
  the joiner at their join index, marked implicit, so a joiner who never
  runs a client sits inside the section 11 staleness machinery. An implicit
  confirm is only good for abandonment (`solo_from`): a plain settle still
  needs the joiner's own `sc`. Otherwise the host could pin the join and
  settle at once, banking the joiner a forfeit they never consented to.
- **Monster scaling (ENGINE_BATCH item 18).** A co-op run spawns
  `base * (n + 1) / 2` monsters for the n participants present at the start
  (base is `8 + depth * 2`, the solo count). A joiner brings their seat's
  share at activation: the difference between the counts for n and n - 1
  entered, drawn from the game stream, never on a living monster and never
  within Manhattan 5 of anyone active. The opening clear is around each
  entry spot rather than each participant, so a party at one gate clears
  one patch.
- **Setups need no snapshot.** Stat and inventory moves are frozen for the
  whole of any visit, so a joiner's on-chain state at settlement is the
  state they walked in with, exactly as the host's is. The replay keeps
  building `PlayerSetup` from current player state.
- **Rewards need no special case.** The section 5a pools split by damage
  dealt, so a late arrival earns proportionally less by construction. There
  is no participation bonus and no scaling by time present (the population
  scales with the party, above, but the split rule does not change).
- **A run nobody joins.** The visit is active with one participant and
  settles through the ordinary single-participant path. There is no lobby
  to expire, so `VISIT_OPEN_TIMEOUT` stops applying to co-op entirely.
- **Backward compatibility.** Every participant of an existing visit has
  `joined_at_action = 0`, no participant is ever pending, and the replay is
  byte-identical to Phase 2. Solo remains byte-identical as always.

`RULES_VERSION` bumps: the replay depends on the join index and on the
pending state. The co-op parity fixtures re-pin, with a new vector covering
a mid-run join.
