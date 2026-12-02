# SPEC: fog-of-war duels with PSI, phase 1

_Status: **draft** 2026-10-02. Phase 1 of `STRATEGY_psi_fog_of_war.md`
("duel PvP in a 2-party channel"), which is Phase 4b of
`SPEC_multiplayer_pvp.md`. Sequenced after the minimal Phase 5 of
`PLAN_after_4a.md` (duel spawn separation and the multi-tile travel action,
PR #17), whose code it builds on. That merged to `main` on 2026-12-01
(`RULES_VERSION` 2), and section 4c's question was answered from PSI_Cpp
the same day. **Build steps 0 to 4 of section 12 are done on the GSP
side** (branch `pvp-fog`, `RULES_VERSION` 3): the visit flag, the engine
rules, the parity vectors and settlement. In the frontend the engine
mirror reproduces the vectors and the PSI module (step 5) matches PSI_Cpp
byte for byte. The runner plays hidden stretches (`src/net/fog.ts`) and
a two-client convergence test with cheating peers passes (steps 6 to 8).
The app plays one: a "Fog of war" option when hosting, the session built
from the visit's flag, the field of view drawn from `Sees`, the opponent
shown only as last seen while out of sight, and a two-browser run
(`npm run duel:fog` in the frontend) that hosts, hunts, fights and
settles a fog duel on the devnet._

A Phase 4a duel is played with public positions: every round reveals both
actions, so each client runs the whole shared simulation. This document
specifies the variant in which neither duellist learns where the other is
until they are in sight of each other, while the GSP can still replay the
run and bank the result exactly as it banks a 4a duel. It reuses the 4a
round (commit, reveal, apply), the per-round reseed, the merged log format,
`sc`/`s` consent, checkpoints and abandonment. What it adds is one
consensus rule (how a round is played while the duellists are apart), one
consensus function (a symmetric field of view), and one off-chain exchange
(a PSI query per hidden round). The GSP does not link a PSI library in
phase 1.

## 1. The problem a fog duel has to solve

Hiding the opponent's position from the screen is not enough. In 4a every
round reveals both actions, and the spawn points are public, so either
client can dead-reckon the opponent's position from the log with no error at
all. And the 4a engine needs both positions to run at all: bumping, combat,
monster targeting and the travel action's stop condition all read them.

So a fog duel has to change three things at once:

- **Actions in a hidden round are not revealed during play.** They are
  committed (as in 4a) and opened later, at the next point where the two
  duellists are in sight of each other anyway (section 5).
- **A hidden round must not need the opponent's state to apply.** Section 3
  makes that true by construction: nothing in a hidden round can interact
  with the opponent, and the arena is cleared of the shared things that
  would (section 2).
- **Each client must learn, every hidden round, whether the opponent came
  into sight, and nothing else.** That is the PSI query (section 4).

## 2. Definitions

- **Fog duel.** A duel visit (`mode: "duel"`) opened with `"fog": true` on
  `v`. The flag is stored on the visit row (`visits.fog`, default 0), shown
  by `listvisits` and `getvisitinfo`, and fixed for the visit's life, so
  whether a run is fogged is committed on-chain state and never either
  player's claim. Every 4a duel and every co-op visit has `fog = 0` and
  takes none of the paths below.
- **Hostility.** Both participants of a fog duel are hostile for the whole
  visit, as in 4a (SPEC_multiplayer_pvp section 1). There is no
  ally-then-betray transition, which answers the strategy document's first
  open question for this phase: the predicate is `mode == "duel"`, and it
  never changes mid-visit.
- **Clean arena.** A fog duel spawns no monsters and no ground items
  (`SpawnMonsters` and `SpawnGroundItems` are skipped; this is the "one-line
  spawn switch" of SPEC_multiplayer_pvp decision 6). Monsters chase the
  nearest player and ground items can be taken by either side, so either
  would let one client's world depend on where the hidden opponent is, and
  would leak it besides. Bag items (potions, equip, unequip) stay, since
  they touch only the player who uses them. Skipping the spawns changes the
  RNG stream after setup, which does not matter: a duel reseeds before every
  round's actions (SPEC_multiplayer_pvp section 3).
- **Sight.** `Sees(p, q)` for two floor tiles p and q is true when
  `dx*dx + dy*dy <= SIGHT_RADIUS*SIGHT_RADIUS` and the Bresenham line from p
  to q, OR the Bresenham line from q to p, has no wall tile strictly between
  its endpoints. `SIGHT_RADIUS` is 8, the radius the frontend already
  renders. In engine terms it is
  `HasLineOfSight(p, q) || HasLineOfSight(q, p)` plus the radius check,
  reusing the existing Bresenham walk (which skips both endpoints). The
  "or" makes `Sees` symmetric by construction, which the protocol depends
  on (section 4); `HasLineOfSight` alone is not, since the two directions
  of a Bresenham line can pass through different tiles. It is integer-only, so it can live in
  both engines byte-identically. Two consequences used below: a tile always
  sees itself, and two adjacent tiles (including diagonally) always see each
  other, because there is no tile strictly between them.
- **Fog spawn.** A 4a duel puts participant 1 exactly
  `DUEL_SPAWN_SPACING` walking steps in from its entry anchor
  (SPEC_multiplayer_pvp section 2d). With a sight radius of 8 that tile is
  often in view of participant 0 when both came through the same gate (in
  213 of 800 sampled same-gate arenas), and the duel would open in
  contact. So a fog duel carries the same breadth-first walk on, in the
  same order, and places participant i on the first tile it dequeues that
  is floor, at least `DUEL_SPAWN_SPACING * i` steps from the anchor, and
  neither occupied nor seen (`Sees`) by any participant placed before it.
  If the anchor's area holds no such tile, the 4a rule applies unchanged.
  Participant 0 is placed exactly as in 4a. Spawn positions are public
  either way; the point is only that round 0 is hidden. The rule
  guarantees out of sight, not far apart: down a long straight corridor
  it stops at 9 steps, one tile beyond the radius.
- **In contact.** The duellists are in contact at a moment when
  `Sees(position_0, position_1)`.
- **Open round, hidden round.** Round t is **open** if the duellists are in
  contact at the start of the round (the positions after round t-1, or the
  spawn positions for t = 0), and **hidden** otherwise. The mode of every
  round is therefore a function of the replayed state; nobody declares it.
- **Opening.** The message in which a duellist reveals the actions and
  salts of every hidden round since its last opening (section 5).
- **`N_TRAVEL`.** The most tiles one action can move a player:
  `TRAVEL_MAX_STEPS` = 8, the cap on the travel action of the minimal
  Phase 5 (SPEC_multiplayer_pvp section 2e).

## 3. Rounds

### 3a. Open rounds

An open round is a 4a round with no change at all: commit, reveal, reseed,
apply both actions in canonical order (SPEC_multiplayer_pvp section 2),
including bump-to-attack and whatever the travel action does in 4a. Both
clients know both positions at its start, so they can run it.

### 3b. Hidden rounds

1. **Commit.** Each duellist chooses its action and a fresh 16-byte salt
   and computes the commitment with the 4a preimage, unchanged
   (`DuelCommitPreimage`, SPEC_multiplayer_pvp section 2). The commitment is
   sent attached to the duellist's first PSI flight of the round (section
   4c), not in a step of its own.
2. **Apply locally.** Each client applies **its own** action only, under the
   step rules below, and records its positions at every sub-step. It does
   not know the opponent's action and does not need it.
3. **Query.** The two run the round's PSI exchange (section 4). Both learn
   `k*`, the first sub-step at which the duellists were in contact, or that
   there was none.
4. **Resolve.** No contact: the round is over, nothing is revealed, and the
   next round is hidden. Contact at `k*`: both duellists' movement this
   round is cut at sub-step `k*` (step rules below), and each sends its
   opening (section 5). The next round's mode is then decided by `Sees` on
   the positions after the cut, which both now know.

Nothing is reseeded by the clients during a hidden round, because nothing
draws: there are no monsters, no ground items, no combat (the duellists are
never adjacent at the start of a hidden round, by the contact rule), and
using or equipping a bag item draws nothing. The GSP's replay still reseeds
at the 4a point, since it holds both salts by then; the reseed is harmless
because no draw follows it before the next round's reseed. That a hidden
round makes no draw is checked by the parity tests on both sides (the RNG
state after its actions equals the state its reseed left), not asserted
at run time.

**Step rules (consensus).** A hidden round is played in `N_TRAVEL`
sub-steps, k = 1 .. N_TRAVEL, by both duellists in lockstep, not in
canonical order:

- A non-move action (use, equip, unequip, wait) takes effect before
  sub-step 1 and the player then holds still for every sub-step.
- A one-tile move happens at sub-step 1; the player holds still after it.
- A travel action advances one tile per sub-step under the Phase 5 rules
  for walls, and holds still once it stops.
- After each sub-step k, if the duellists are in contact, `k* = k` and both
  stop: neither takes sub-steps after k*, whatever its action had left.
  This is the travel action's "stop when the opponent comes into view"
  applied where it can be: in a hidden round neither client knows where the
  opponent is, so the check happens once both positions are known to the
  replay, and the PSI query (section 4) is how the clients learn the same
  `k*` the replay computes.
- A step is taken if the target tile is in bounds and not a wall, and
  nothing else: the arena is clean and the opponent is out of reach, so
  the walk is a function of the terrain and the player's own action. A
  move or travel whose first step is blocked is not applicable, which a
  duel plays as a wait (SPEC_multiplayer_pvp section 2): the player holds
  still. This uncut walk, a position after each of the `N_TRAVEL`
  sub-steps, is what a client computes on its own (`HiddenWalk` in the
  engine) and builds its PSI position set from.
- If the two would occupy the same tile at k*, the one who stepped onto it
  at k* stays on its tile from sub-step k* - 1 instead (participant 1 if
  both stepped). That tile is free, because at k* - 1 they were not in
  contact, and two players who are not in contact are at least two tiles
  apart. This is the only way a hidden round can put them on one tile, and
  it is resolved after both are revealed, so both clients can apply it.
- A gate exit is a concession, exactly as in 4a, and takes effect before
  sub-step 1. It ends the duel, and the conceder's client sends its opening
  at once so the duel can settle. A conceder who does not is a staller
  (section 7), and the outcome is the same loss. In the log the two
  action entries of a round still appear in canonical order, as in 4a, so
  a concession by participant 0 ends the log before participant 1's
  action entry, and a concession by participant 1 follows participant
  0's action entry, whose movement is then never walked.

Why lockstep rather than canonical order: in canonical order, participant
0's whole travel happens before participant 1 moves, so "did they come into
sight during the round" would depend on an order that neither player
experiences. Lockstep is what both screens show, and it makes the contact
check symmetric. Open rounds keep canonical order because their actions
can interact (an attack, a block), and 4a already defines that.

Why nothing in a hidden round can interact: at its start the duellists are
not in contact, so they are at least two tiles apart (adjacent tiles always
see each other). At every later sub-step either they are still not in
contact, so still apart, or contact is detected and both stop there. No
bump, block or attack can happen, so each client's local application of its
own action is exactly what the replay will compute for that player.

## 4. The PSI query

### 4a. What each side puts in

The round's question is "is there a sub-step k at which participant 1's
position was in participant 0's sight?". By the symmetry of `Sees` that is
the same as asking it the other way round, so one pair of sets answers it
for both. PSI_Cpp's exchange only gives the result to one side, though, so
the round runs it twice, once with each duellist asking (section 4c); the
second run uses the mirrored sets, participant 1's sight against
participant 0's positions. The sets, written for one direction:

- Participant 0's set X_0: every pair (k, q) with k in 1 .. N_TRAVEL and q a
  tile a player can stand on (any non-wall tile: floor or gate) with
  `Sees(position_0[k], q)`. Gate tiles must be in it, since a duellist
  can stand on one.
- Participant 1's set X_1: the pairs (k, position_1[k]) for k in
  1 .. N_TRAVEL. Exactly N_TRAVEL elements, always.

X_0 ∩ X_1 is non-empty exactly when there was contact, and its smallest k
is `k*`. The sets are built from the uncut walk, since neither side knows
`k*` yet; nothing after `k*` affects the smallest match, and the cut is
applied once it is known.

Each pair is encoded as the element string

```
"rog-psi-elem-v1\n" || visitId || "\n" || round || "\n" || k || "\n" || x || "\n" || y
```

with decimal integers. Binding the visit and round means an element can
never be matched across duels or rounds.

**Padding.** X_0's real size varies with the terrain, and its size would
leak where participant 0 stands (a corridor sees less than a hall). So X_0
is padded to exactly `N_TRAVEL * SIGHT_CELLS` elements, where
`SIGHT_CELLS` = 197 is the number of lattice points with
`dx*dx + dy*dy <= 64`, an upper bound on any one sub-step's sight set.
Padding element j (j = 0, 1, ...) is

```
"rog-psi-pad-v1\n" || visitId || "\n" || round || "\n" || j
```

which can never equal a real element, so padding never produces a false
match, and is a deterministic function of public data, so an audit can
check it. X_1 needs no padding. With `N_TRAVEL` = 8 that is 1576 elements
against 8; at PSI_Cpp's measured rate (about 5,000 cells a side in 129 ms)
that was estimated as tens of milliseconds of crypto and roughly 50 KB
per flight. **Measured 2026-12-01, both are worse.** PSI_Cpp's frozen
line format carries each 32-byte value as 43 base64url characters and a
newline, so the tag body is 69,351 bytes and a first or second message
about 70 KB. And in the browser the first TypeScript port
(`@noble/curves`) takes about 2.1 s to produce one message's 1576 tags
(about 0.9 s in Chromium), and the same again to audit one opened round.
The tens of milliseconds hold for libsodium only: `libsodium-wrappers-sumo`
measured about 0.095 ms an element, so about 150 ms a flight. See section
11. With the exchange run in both
directions (section 4c) each duellist holds one padded sight set a round,
so each sends one flight of that size. If the relay finds that heavy, the
lever is sampling contact at fewer sub-steps, not dropping the padding.

**Padding to the map's bound (client protocol, 2026-12-02).** 197 is the
open-field bound, but rooms are at most 8 by 7 and no tile of a generated
map sees anywhere near it (across 18 maps: median 36, at most 86), so
about 80% of each flight was padding. The frontend now pads to
`N_TRAVEL * cap` elements, where `cap` is the most tiles any non-wall
tile of the duel's map sees under the sight predicate above. It is a
function of the public map only, constant for the whole duel, and never
depends on where either duellist stands, so set sizes and the work per
flight still say nothing. Both clients compute it, the first two flights
carry it, and a mismatch stops the duel as a client version mismatch.
The GSP never sees an exchange, so this needs no `RULES_VERSION` bump;
the PSI_Cpp vectors keep the open-field size. Frontend PR #21.

### 4b. Randomness and binding

All of a duellist's randomness for the round's exchange (blinding scalars,
any shuffle) is derived, as PSI_Cpp's commit-reveal layer requires, from
one per-round seed:

```
psiSeed_i,t = SHA-256("rog-psi-seed-v1\n" || visitId || "\n" || t || "\n" || i || "\n" || hex(s_i))
```

with s_i the round's salt from section 3b, written as lowercase hex
exactly as the 4a reveal entry carries it. So the 4a commitment, which
binds the action and the salt, already binds both things PSI_Cpp's per-turn
commitment has to bind: the input set (a function of the committed action
and the state before the round) and the seed (a function of the salt). No
second commitment is needed. Elements are handed to the PSI implementation
in ascending byte order of their element strings, so that given the seed
every byte a duellist sends is fixed, which is what makes a transcript
auditable.

Because the exchange runs in both directions (section 4c), a duellist draws
randomness twice a round, once in each role, and the two must not share a
scalar. PSI_Cpp already separates them: `psiSeed_i,t` is handed to it as
the turn seed (`seed_P(t)` in its `commit_reveal_spec.md` section 3; the
master key above it is not used), and `DeterministicRng(psiSeed, 0, dir)`
in `src/derivation.h` derives the Bob-role scalar and the Alice-role
blinding chain from `subseed(seed, level 0, dir, role)`. Its context
strings (`PSI-subseed-v1` and the rest) are frozen in that header and
become part of this spec's parity surface. Its seed-derived dummies and
its own per-turn commitment are not used: padding is section 4a's public
strings, and the commitment is 4a's.

The salt is never revealed while its round is hidden, because on an 80x40
grid a revealed blinding scalar is a revealed position (the strategy
document's disclosure note): anyone holding it can test candidate cells
against the transcript. It is revealed in the opening, when the position is
revealed anyway.

### 4c. The exchange

Phase 1 uses PSI_Cpp's 2-party exchange at a single mesh level (the cascade
buys nothing at segment scale), participant 0 as the holder of X_0. The
requirement on it:

- **Both sides compute the intersection from the flights themselves.**
  Neither relies on the other's word for `k*`; a flight that announces a
  result rather than carrying the material to compute it is not acceptable,
  because the receiver could not check it until the opening.
- Each duellist's commitment (section 3b) travels with its first flight, so
  it is on the wire before the duellist has learned anything from the
  round's exchange.

**PSI_Cpp's tag mode gives the result to one side only** (confirmed
2026-12-01 against PSI_Cpp at `b7939f4`, first from its docs and headers
and then from `src/psi_protocol.cpp` during the port). The querier, its "Alice" role, computes the intersection in
`aliceFinalizeIntersectionTags`; the other side, "Bob", sends one
membership tag per element and transforms the querier's blinded points,
and learns nothing but the padded set size. So phase 1 runs the exchange
in both directions each round, which is also what PSI_Cpp's own
commit-reveal layer does (`commit_reveal_spec.md` section 2, and
`runRecordedExchange` in `src/session.h`: six signed flights a turn, three
per direction). By the symmetry of `Sees` the two answers must agree; a
disagreement is a lie by one side and is caught at the opening like any
other (section 6).

Direction and roles. `dir` 0 is participant 0 querying, `dir` 1 is
participant 1 querying, matching PSI_Cpp's byte. In each direction the
querier (Alice) puts in its own N_TRAVEL positions and the other duellist
(Bob) puts in its own padded sight set. That is the cheap way round: the
large set travels once, as 32-byte tags, where as the querier's set it
would travel twice (blinded out, transformed back) and cost the other side
a scalar multiplication per element. This assignment is a recommendation
from the message shapes, not a measurement; step 5 should confirm it with
`psi_bench`-style numbers before the vectors are pinned.

The six flights pack into three messages, since a duellist's tags and its
blinded points depend on nothing the other has sent
(`commit_reveal_spec.md` section 5 allows them in one message):

1. Participant 0 to 1: its commitment, its tags (as Bob for `dir` 1) and
   its blinded positions (as Alice for `dir` 0).
2. Participant 1 to 0: its commitment, its tags (as Bob for `dir` 0), its
   blinded positions (as Alice for `dir` 1), and the transform of
   participant 0's blinded points. Participant 0 can now compute `k*`.
3. Participant 0 to 1: the transform of participant 1's blinded points.
   Participant 1 can now compute `k*`.

A hidden round is therefore three one-way messages, about a round trip and
a half, against two full round trips for an open round. Hiding positions
does not slow the duel down. Two things follow from the packing.
Participant 1 commits after it has seen participant 0's first message,
which is safe because tags and blinded points reveal nothing without the
scalars behind them. And participant 0 learns the round's answer one
message before participant 1 does, and could go silent instead of sending
message 3; section 7 covers that.

PSI_Cpp's C++ entry point for the querier
(`aliceProcessBobTagMessageFromElements`) takes Bob's tag message as an
argument, but only stores it: the blinding reads the querier's elements
and seed alone, and the tags are first read at finalisation. Verified in
the code and by PSI_Cpp's new `psi_vectors` tool, which gets identical
blinded bytes against an empty tag message. So blinding in message 1,
before any tags have arrived, is sound, and the PSI-flight vectors
(section 10) pin the bytes.

**Receivers check counts (normative).** A duellist refuses, on receipt, a
tag body that does not hold exactly `N_TRAVEL * SIGHT_CELLS` (1576) tags,
or a blinded or transformed body that does not hold exactly `N_TRAVEL`
(8) points, and treats the sender as a staller (section 7). Without the
check a lying querier could send thousands of blinded points and learn
the opponent's whole sight set in one round, to be caught only at the
next opening. Bodies are parsed strictly: only the canonical line format
is accepted.

One thing this packing costs phase 2: PSI_Cpp's `audit.cpp` walks a
transcript in order and rejects a direction's blinded flight that comes
before its tags, which is exactly what message 1 does for `dir` 0. A
transcript recorded in wire order will not pass that audit as it stands;
either the records are reordered per direction before auditing or the
audit is relaxed. The client's own audit (section 6) does not have the
problem.

### 4d. What leaks

Per hidden round, each duellist learns whether the two came into sight and,
if they did, at which sub-step and (in the intersection) where participant
1 stood at those sub-steps, which the opening that follows reveals in full
anyway. That "no contact" is itself information is inherent to fog of war,
not to this protocol. Set sizes are constant, so a flight's length says
nothing. Commit timing says when a player chose, not what, exactly as in
4a.

Two smaller leaks, both closed by the opening that follows and so
accepted in phase 1. Padding is public, so it hides the size of a sight
set from an honest querier only: a lying one can put padding strings in
its own set and count the matches, the same class of lie as probing
cells, caught at the opening. And because elements are sorted, real ones
always precede padding, so the index of a matched tag tells the querier
how many of the other side's real elements sort before it. Both would
matter if a later version opened less than the full route (section 10);
a seed-derived shuffle in place of the sort would fix the second.

The opening reveals the route each player took since the last opening,
which is more than "where are you now". In a clean arena the route carries
little (there is nothing to have picked up or found), and it buys immediate
auditing (section 6). A later version could open only the current state at
contact and defer the route to settlement; that is noted in section 10, not
built.

## 5. Openings and the merged log

When contact is detected in a hidden round, and at the end of the duel,
each duellist sends an **opening**: for every hidden round since its last
opening, in order, the round number, its action and its salt. The opening
is checked on receipt (section 6). Once both openings are in, each client
writes those rounds into the merged log in exactly the 4a per-round form
(SPEC_multiplayer_pvp section 6):

```
{ "i": 0, "type": "commit", "h": "..." }
{ "i": 1, "type": "commit", "h": "..." }
{ "i": 0, "type": "reveal", "s": "..." }
{ "i": 1, "type": "reveal", "s": "..." }
{ "i": 0, ...action... }
{ "i": 1, ...action... }
```

The settled log is therefore indistinguishable in format from a 4a duel's.
No entry records whether a round was hidden, because the replay recomputes
it from positions, and none carries a PSI flight: the transcripts are a
parallel record each client keeps (section 6), not part of the log. That
answers the strategy document's third open question: transcripts do not
ride in the consented state. They would cost tens of kilobytes of calldata a
round for nothing the phase 1 GSP checks.

The action recorded for a hidden round is the one committed to, as in 4a.
The cut rule of section 3b is an engine rule, like 4a's invalid-action
substitution, not a log rewrite.

**Checkpoints only at openings.** A `sc` checkpoint covers a log prefix,
and the hidden rounds since the last opening are not in either client's log
yet, so checkpoints can only be taken at the duel's start (the length-0
confirm activation already records), after each opening, and at the end.
During a hidden stretch the heartbeat re-sends the confirm at the same `n`,
which the GSP already accepts: it refuses only a shorter prefix than the
one on file.

## 6. What is audited, and by whom

**Each client audits the other at every opening.** For each opened round it
checks the commitment against the revealed action and salt (as 4a does at a
reveal), replays the opponent's moves from the last known state to get its
positions, recomputes the opponent's input set and seed, recomputes every
byte the opponent should have sent in that round's exchange, and compares
them with what arrived: PSI_Cpp's `psi_audit`, run by the client. It also
checks that the `k*` each round produced is the one the replay gives. Any
mismatch is fraud by the opponent. The client then stops: it does not sign
anything that contains the opened rounds, keeps its transcripts, and keeps
heartbeating its last good checkpoint (section 7).

Every client keeps every flight it sent and received for the life of the
duel and after it, alongside the merged log. Phase 1 has no use for them
beyond its own audit; phase 2 is where they become evidence.

**The GSP audits the outcome, not the transcripts.** A fog duel is settled
by the existing `s`/`sc` moves over a 4a-format log, and the replay in
`ApplySettlementBody` checks, in fog mode:

- the clean arena (no monster or ground-item spawn);
- every commitment against its reveal (existing 4a check);
- each round's mode, recomputed from the replayed positions with `Sees`;
- hidden rounds under the section 3b step rules, including the cut at
  `k*` and the same-tile rule, with the replay's own `k*`;
- open rounds as 4a;
- the winner and every claim, as 4a.

What the GSP does not do in phase 1 is look at a PSI flight. It does not
need to: a lie in an exchange changes what a client believes, never what
the replay computes, so a settled fog duel always has the outcome honest
play would have produced from the committed actions. The only thing a lie
can buy is information during play, and section 7 is about why that does
not turn into a banked win.

## 7. Cheating, stalling and abandonment

The ways to deviate, and where each ends:

- **Lying in an exchange** (a wrong set, a wrong seed, a corrupted flight),
  whether to hide or to see more. It is caught at the next opening by the
  victim's audit. Inflating your sight set to see more also produces
  contact, which forces an opening at once, so the lie is caught the same
  round. A caught cheat can never get the victim's consent to a log that
  contains it, and the GSP would not bank a different outcome anyway.
- **Refusing to open, or to finish an exchange.** Indistinguishable from
  vanishing, and the existing machinery handles it: the staller's last
  confirm goes stale after `ABANDON_WINDOW_BLOCKS`, the opponent settles the
  prefix up to the last opening with `solo_from` equal to its length, and
  the absent duellist is the loser (SPEC_multiplayer_pvp section 7). The
  hidden rounds since the last opening are simply not in the settled log,
  exactly as an unrevealed 4a round is not. This includes participant 0
  withholding the round's third message after reading the answer from the
  second (section 4c): it has learned one round's contact bit that
  participant 1 has not, and the price of keeping it is the duel.
- **Lying, getting caught, and then outlasting the victim.** This is the
  one gap phase 1 leaves open. After a detected fraud both sides hold the
  same last checkpoint. The victim must keep heartbeating it or the cheat
  can abandon the victim and settle that prefix as the winner; the cheat
  must keep heartbeating or be abandoned. It is a war of attrition, paid in
  gas, that ends in a loss for whoever stops first, or in a void
  (`DUEL_ABANDON_TIMEOUT`, both stakes refunded) if both stop. A cheat
  therefore never banks a win through a caught lie, but can turn a likely
  loss into a refund at the cost of out-waiting the victim. The same
  stand-off already exists in 4a for a player who refuses to reveal and
  keeps heartbeating; fog duels widen it because a hidden stretch is longer
  than one round. Phase 2 closes it (section 9).

## 8. What is reused, and what is new

Reused unchanged:

- the 4a commitment preimage, salt, per-round reseed, concession, winner
  rule, stakes and escrow, settlement awards, and the `sc`/`s` moves;
- the merged log format and its canonical hash and compact encoding (no new
  entry kinds);
- checkpoints, staleness, `solo_from` and the absent-is-loser rule;
- the relay as a dumb pipe, and the duel runner's commit tick
  (SPEC_multiplayer_pvp section 2c), which in a hidden round bounds the
  commit-plus-first-flight step;
- the Phase 5 spawn separation and travel action, as they ship.

New, consensus (both engines, byte-identical, one `RULES_VERSION` bump):

- `visits.fog`, the `fog` field on `v`, and its RPC exposure;
- the clean-arena switch for fog duels;
- `Sees` and `SIGHT_RADIUS`;
- the hidden-round step rules: lockstep sub-steps, the contact cut, the
  same-tile rule, and the round-mode computation.

New, client only (frontend):

- the PSI exchange: element encoding, padding, seed derivation, flights
  in both directions, intersection, and the audit. `psi-demo` supplies the
  tag-mode primitives; the deterministic derivation and the audit are
  ported from PSI_Cpp (section 11);
- two relay message kinds, a PSI flight and an opening, or the same two
  modelled as action types the way 4a models commit and reveal; that choice
  is the runner's, not consensus;
- the runner's hidden-round path: commit with the first flight, apply own
  action, read `k*`, cut, open, fill in the log, checkpoint;
- transcript retention;
- rendering: the opponent is drawn only while in contact, with a "last
  seen" marker otherwise, and the player's own field of view in a fog duel
  is drawn from `Sees`, not from the floating-point ray caster in
  `render/fov.ts`, so that what the screen shows is exactly what the
  protocol reveals.

Not needed in phase 1: a libxayagame state channel. "2-party channel" in
the strategy document means the duel's existing session (relay plus `sc`
checkpoints), which is what 4a runs on. The true state channel is Phase 3,
which `PLAN_after_4a.md` deliberately puts off.

## 9. Phase 2, for orientation

Phase 2 closes the attrition gap with an on-chain challenge:

- each flight and opening is signed with a per-duel session key that `v`
  and `j` register, so a transcript is attributable;
- a challenge move posts the disputed round's signed flights, and the
  accused must post that round's opening within a window or lose;
- the GSP links PSI_Cpp's `audit` module, recomputes the disputed round's
  bytes, and settles against whoever produced the first wrong byte;
- bonds or challenge deposits price frivolous challenges.

Evidence exposes only the disputed round, because the seed is per round.
Transcripts retained in phase 1 should be auditable by phase 2's C++ audit,
which is why section 10 pins PSI vectors across languages now.

## 10. Parity vectors and tests

Same PARITY-line discipline as `tests/duel_parity_tests.cpp`, reproduced
byte-for-byte by the frontend's `npm test`:

The engine vectors live in `tests/fog_parity_tests.cpp` (lines
`PARITY-FOG-SEES`, `PARITY-FOG-SPAWN`, `PARITY-FOG-WALK`, `PARITY-FOG`,
`PARITY-FOG-ABANDON`); the settlement tests are `FogSettleTests` in
`tests/duel_tests.cpp`.

- `Sees`: the sight set from a handful of pinned tiles of the pinned dungeon
  (as a hash and a count), plus its symmetry checked over every pair of
  floor tiles of that dungeon in the C++ test.
- The fog spawn on the pinned dungeon, and on one where the walk has to
  carry on past the 4a tile.
- The uncut hidden walk for a handful of actions from the spawn tiles.
- A scripted fog duel with pinned salts: a hidden stretch with no contact,
  a travel cut at `k*` > 1, a same-tile resolution, an open round with an
  attack, and a win; the settle hash and the claims.
- An abandonment settle during a hidden stretch (prefix up to the last
  opening, staller absent).
- Element strings, padding strings and `psiSeed` for a pinned visit, round
  and salt.
- PSI flights for a pinned seed and pinned sets, matched between the
  frontend's implementation and PSI_Cpp's, so phase 2 can audit what a
  browser sent in phase 1. This one needs PSI_Cpp's own vectors.

Every existing vector (solo, co-op, 4a duel) must stay byte-identical: a
visit with `fog = 0` takes none of the new paths.

The adversarial side lives in the frontend's convergence test rather than
`devnet/adversarial_test.py`, since the GSP never sees an exchange: a
runner that lies in each of the section 7 ways, against an honest runner
that must detect it at the opening.

Later options deliberately not in phase 1: opening only the current state
at contact and deferring the route to settlement; folding the commitment
into the first flight entirely; sampling contact at fewer sub-steps.

## 11. Dependencies and open points

- **Spawn separation is smaller than sight. DECIDED 2026-12-01: the fog
  spawn rule of section 2**, which walks participant 1 on until it is out
  of participant 0's sight. The original concern, kept for the record:
  the minimal Phase 5 shipped at 8 walking steps
  along the way in from the gate, and `SIGHT_RADIUS` is 8, so a fog duel
  would usually start in contact and play its first rounds open. The protocol is correct either way; the hidden game starts when
  someone breaks line of sight. If the hunt should start from the first
  round, fog duels want a larger spacing, or a placement that puts the two
  out of line of sight. That is a playtesting call. The Phase 5 spacing is
  now fixed for 4a duels, so a different number here is a fog-only rule,
  inside this spec's own `RULES_VERSION` bump.
- **Travel's "in view" in a fog duel.** Phase 5 stops a travel when the
  opponent is in view by `HasLineOfSight` from the traveller, which is one
  direction of `Sees`. In a fog duel the opponent stop uses `Sees`
  instead, so that "in view" means the same thing to the travel action, to
  the round mode and to the PSI query. Co-op, solo and 4a duels keep the
  Phase 5 rule unchanged. The other Phase 5 stops (a monster in view, a
  ground item underfoot) cannot fire in a clean arena.
- **psi-demo and PSI_Cpp are outside this project.** The frontend half
  needs `EdwardAThomson/psi-demo` (the protocol-parity JS implementation)
  vendored or added as a dependency, and the PSI vectors need PSI_Cpp. Both
  were read on 2026-12-01 (docs, headers and `psi-demo`'s `src/psiCore.mjs`
  exports; not the C++ implementations), which answered section 4c. What
  that reading found: `psi-demo` has the tag-mode primitives with the same
  domain string as PSI_Cpp (`PSI-membership-tag-v1`) but draws system
  randomness only. It has no seeded derivation, no two-direction session
  and no audit. Those exist only in PSI_Cpp (`src/derivation.h`,
  `src/session.h`, `src/audit.h`) and have to be ported to TypeScript, so
  step 5 is a port with `psi-demo` as its starting point, not a vendoring
  job. PSI_Cpp's `commit_reveal_spec.md` is itself draft v0.1; the context
  strings this spec leans on are marked frozen in `src/derivation.h`, but
  its serialization is still flagged as possibly moving from line-based to
  binary. **Settled 2026-12-01: the line-based format is frozen as v1**
  (on Xaya the GSP is not gas-metered, so size matters less than not
  breaking a format that becomes evidence), and the PSI-flight vectors
  are pinned against it. The freeze and the `psi_vectors` tool that emits
  the vectors sit uncommitted on PSI_Cpp's `freeze-line-format` branch.
- **The browser crypto was too slow as first ported. Addressed
  2026-12-01.** On `@noble/curves`, a message took about 2.2 s to build
  and an opened round about 2.6 s to audit. The PSI module now puts the
  group operations behind a backend interface (`src/psi/backend.ts`) with
  `libsodium-wrappers-sumo` 0.8.4, the library PSI_Cpp itself uses, as the
  default once `initPsi()` has run, and `@noble` kept as a cross-checked
  fallback. Both reproduce every PSI_Cpp vector. Measured per flight:
  about 180 ms in node and about 260 ms in headless Chromium, with an
  audit costing the same per opened round, so a ten-round hidden stretch
  audits in under 3 s. The browser fetches two ES modules, about 190 KB
  gzipped together, with the WebAssembly embedded. Still open: the work
  runs on the page's main thread (a web worker would keep input
  responsive during a flight), and the runner's hidden-round deadline is
  not yet tuned to these numbers.
- **The frontend had no runtime dependencies and no bundler.** The PSI
  module brings two (`@noble/curves`, `@noble/hashes`, pinned exactly),
  plus `libsodium-wrappers-sumo`, which a browser cannot resolve from bare
  imports. Nothing in the page imports the module yet. The intended route
  is an import map in `index.html` over a vendored copy of the pinned
  packages (four entries: the two `@noble` prefixes, and the
  `modules-sumo-esm` builds of `libsodium-wrappers-sumo` and
  `libsodium-sumo`), which was checked in headless Chromium; a bundler is
  not needed. Done: `npm run build` in the frontend copies the packages
  into `dist/vendor/` (`tools/vendor.mjs`), `index.html` carries the map,
  and the deploy script builds with it.
- **`SIGHT_RADIUS` and `N_TRAVEL` are consensus.** Changing either after
  launch is a `RULES_VERSION` bump, and the padding size follows from both.

## 12. Build order

Each step is testable on its own, and the parity vectors gate the
consensus steps, as in SPEC_multiplayer_pvp section 13. Work on a branch
(`pvp-fog` in both repositories), merged to `main` only when a fog duel is
playable end to end.

0. **Prerequisites.** PR #17 (minimal Phase 5) merged: done 2026-12-01.
   Section 4c answered from PSI_Cpp: done, the exchange runs in both
   directions. Fog spawn spacing: decided (section 2). PSI_Cpp's
   line-based wire format: frozen by decision on 2026-12-01. Still to
   do: add `psi-demo` and PSI_Cpp to the project's sources.
1. **Schema and moves (done).** `visits.fog`; `fog` on `v`, accepted only with
   `mode: "duel"`; exposed by `listvisits` and `getvisitinfo`. A visit
   without the flag is byte-identical to today, so this step needs no
   rules bump on its own.
2. **Engine, both sides byte-identical (done).** `Sees` and `SIGHT_RADIUS`; the
   clean-arena switch; the round mode; the hidden-round step rules
   (lockstep sub-steps, the cut at `k*`, the same-tile rule, the
   no-draw assertion); travel's opponent stop on `Sees` in fog duels.
   One `RULES_VERSION` bump with a history line in `rules.hpp`.
3. **Parity vectors (done, reproduced by the frontend)** (section 10, all but the PSI-flight one) before
   anything is wired up, reproduced by the frontend's `npm test`.
4. **Settlement (done).** `ApplySettlementBody` in fog mode, with GSP tests for a
   fought-out fog duel, a concession from a hidden round, and an
   abandonment settle during a hidden stretch.
5. **PSI module, frontend (done, on the slow backend; see section 11).**
   In `src/psi/`. Element and padding strings, `psiSeed`, the
   tag-mode exchange from `psi-demo` run in both directions, PSI_Cpp's
   seeded derivation (`DeterministicRng`, `subseed`) and audit ported to
   TypeScript, the intersection and `k*`. Its flights pinned against
   PSI_Cpp (the last section 10 vector).
6. **Transport (done).** Modelled as a fourth action type, `fog`, on the
   existing ordinal streams, which the runner hands to the hidden stretch
   instead of the engine; the devnet relay's per-message cap was raised
   from 4 KB to 96 KB with a per-visit byte cap. The PSI flight and opening message kinds, or the same
   two as action types; the relay stays a dumb pipe.
7. **Runner (done, with one gap).** Not yet: tuning the commit deadline
   to the exchange's cost. A client reloaded in the middle of a hidden
   stretch rebuilds it: the peer's messages come from the relay, its own
   are re-derived from its stored choices and compared with what the relay
   holds, never resent, and it stops if they do not match. The hidden-round path (commit with the first flight, apply
   own action, read `k*`, cut, open, fill in the log), checkpoints only at
   openings with the same-`n` heartbeat between them, the audit on every
   opening and the refusal to sign after a failed one, and transcript
   retention.
8. **Convergence test (done).** `src/net/fog_test.ts`.
   Caught at the opening or on receipt: a different action from the one
   committed, a corrupted tag, too many blinded points, a false position.
   A lie that hides a contact opens nothing that round and is caught by
   the same audit at the next opening, naming the earlier round. Reloads
   at seven points of a hidden stretch all finish with the same log.
   Two runners over the in-memory relay, as
   `coop_test`: an honest pair that hunts, meets and fights, and a liar
   for each section 7 case that the honest runner must catch at the
   opening.
9. **UI.** A fog toggle on the host dialog and in the lobby; the player's
   own view drawn from `Sees`; the opponent drawn only in contact, with a
   last-seen marker otherwise; the round phase in the sidebar.
10. **End to end.** A two-browser fog duel in the Playwright suite (hunt,
    contact, fight; and a stall in a hidden stretch resolved by
    abandonment), and a fog duel in `devnet/smoke_test.py`. The devnet
    part is done: the smoke test hosts, fights (`roguelike-play --duel`,
    duellists travelling so a hidden round's walk is cut at contact) and
    settles a fog duel, and `devnet/adversarial_test.py` (Category 11)
    checks that the GSP refuses a fog duel settled with the log of the
    same duel fought open, the wrong winner over a fog log, and `fog` on a
    co-op visit or as a non-boolean.
