# Security Model — Attack Vectors & Mitigations

## Overview

This document covers known attack vectors against the blockchain roguelike
and the mitigations in place or planned. The game runs on an EVM chain via
Xaya X, with game logic processed by a deterministic GSP.

---

## Segment Scenarios

### Protocol: Clean Segment Run

A legitimate player discovering and completing a dungeon segment.

```
1. DISCOVER — Player submits: {"d": {"depth": 1, "dir": "east"}}
   → On-chain tx mined in block N
   → GSP creates provisional segment at the cell east of the player,
     here (1, 0) from the hub (confirmed=0)
   → Segment seed = dungeon_id + ":" + txid
   → Gates stored in segment_gates, links in segment_links
   → Player's last_discover_height set to N
   → No visit created (player must enter channel separately)

2. ENTER CHANNEL — Player submits: {"ec": {"x": 1, "y": 0}}
   → GSP checks: player is discoverer of linked provisional segment
   → GSP sets in_channel=1, current_x=1, current_y=0
   → Solo active visit created (visit_id=1)

3. LOCAL PLAY — Player's frontend runs DungeonGame locally
   → DungeonGame::Create(seed, depth, stats, hp, maxHp, potions)
   → Seed produces identical dungeon to what GSP would generate
   → Player takes actions: move, attack, pickup, use potion, enter gate
   → Each action recorded in actionLog[]
   → Example: 47 actions over ~3 minutes of play
   → Result: survived=true, xp=68, gold=15, kills=3, exit_gate="south"

4. EXIT CHANNEL — Player submits: {"xc": {"id": 1, "results": {
     "survived": true, "xp": 68, "gold": 15, "kills": 3,
     "hp_remaining": 72, "exit_gate": "south"
   }, "actions": [
     {"type": "move", "dx": 1, "dy": 0},
     {"type": "move", "dx": 0, "dy": 1},
     {"type": "move", "dx": 1, "dy": 0},  ← attack (monster at target)
     {"type": "pickup"},
     {"type": "use", "item": "health_potion"},
     ... (47 actions total)
     {"type": "gate"}
   ]}}
   → On-chain tx mined

5. GSP VERIFICATION — ProcessExitChannel runs:
   a. Look up segment seed + depth from visit → segment table
   b. Read player stats, HP, potions from on-chain state
   c. Parse the 47 actions from the tx
   d. Create fresh DungeonGame from seed (identical dungeon)
   e. Replay all 47 actions one by one
   f. Compare replay result to claimed result:
      - survived: true == true ✓
      - xp: 68 == 68 ✓
      - gold: 15 == 15 ✓
      - kills: 3 == 3 ✓
   g. ACCEPTED — results match

6. STATE UPDATE — GSP applies replay results:
   → Player: xp += 68, gold += 15, kills += 3, hp = 72
   → Player: in_channel = 0, visits_completed += 1
   → Player: current_x/current_y updated to the cell on the other side of
     the exit gate (the neighbouring coordinate, so it cannot disagree)
   → Visit marked completed
   → Segment confirmed (confirmed=1) — now permanent
   → Loot from replay added to inventory (subject to MAX_INVENTORY=50 bag slots)
   → Other players can now travel to this segment
```

---

### Protocol: Malicious Segment Run (Fabricated Results)

A cheating player tries to claim rewards they didn't earn.

```
1. DISCOVER + ENTER — Same as clean run, steps 1-2.

2. CHEAT ATTEMPT — Player modifies frontend or fabricates results:
   → Claims: survived=true, xp=999, gold=999, kills=50
   → But submits empty actions: []
   → Or submits actions that don't match the claimed outcome

3. EXIT CHANNEL — Player submits: {"xc": {"id": 1, "results": {
     "survived": true, "xp": 999, "gold": 999, "kills": 50,
     "hp_remaining": 100
   }, "actions": []}}

4. GSP VERIFICATION — ProcessExitChannel runs:
   a. Look up seed, create fresh DungeonGame
   b. Parse actions: empty list (0 actions)
   c. Replay: game never started, player at spawn point
   d. Replay result: survived=false, xp=0, gold=0, kills=0
   e. Compare to claimed: survived=true vs false ✗ MISMATCH
   f. REJECTED — move is invalid, no state changes

5. CONSEQUENCE:
   → Player remains in_channel=1 (stuck)
   → Visit remains active (not settled)
   → No XP, gold, or loot awarded
   → Player must submit honest action proof to exit
   → Or wait for SOLO_VISIT_ACTIVE_TIMEOUT (200 blocks)
     → Force-settle: the run ends penalty-free (no death, no HP/gold loss),
       in_channel cleared, and the player is stepped back one segment
     → Provisional segment pruned (no valid completion), releasing its coord

6. COST TO ATTACKER:
   → Gas spent on the rejected transaction (wasted)
   → Stuck in channel until timeout (~6 min on Polygon)
   → No rewards banked from the abandoned run
   → Provisional segment lost (must re-discover; discovery cooldown of 50
     blocks still applies)
   → No rewards gained
```

---

### Protocol: Malicious Segment Run (Tampered Actions)

A player tries to submit a modified action sequence.

```
1. SETUP — Player plays honestly for 30 actions, finds good loot.
   Player dies on action 31 (monster kills them).

2. CHEAT ATTEMPT — Player removes the last action (the one where
   they walked into the monster that killed them) and claims survived.
   Submits 30 actions instead of 31.

3. GSP VERIFICATION:
   a. Replay 30 actions — player is alive at action 30
   b. Replay result: survived=false (game didn't end via gate)
   c. Player claims survived=true
   d. MISMATCH → REJECTED

   Note: Even if the player claims survived=false to match, the
   xp/gold/kills from the replay of 30 actions may differ from
   the claimed values (the 31st action may have killed a monster
   that gave XP). Any mismatch → rejected.

4. ALTERNATIVE CHEAT — Player replays honestly but adds extra
   actions at the end (trying to get more kills/loot):
   → The extra actions execute on the replay game state
   → If the game already ended (via gate), extra actions return false
   → If the game didn't end, extra actions may produce different
     RNG outcomes than expected (because the monster drops are
     deterministic — adding an extra "wait" changes all future RNG)
   → The claimed results won't match → REJECTED
```

---

## List of attacks and mitigations

### 1. Fabricated Dungeon Results

**Attack**: Player claims XP/gold/loot they didn't earn by submitting
false results in the `"xc"` (exit channel) move.

**Mitigation**: Action replay verification. The `"xc"` move requires the
player's complete action sequence. The GSP replays the actions on a fresh
DungeonGame from the segment seed. Claimed results must match the replay
exactly — mismatches are rejected. The deterministic dungeon (SHA-256 seed
→ MT19937 RNG → identical layout) makes fabrication impossible.

**Status**: Implemented.

---

### 2. World Map Pollution (Garbage Segments)

**Attack**: Player rapidly discovers segments with no intention of completing
them, polluting the world graph with provisional segments that block other
players.

**Mitigations**:

- **Discovery cooldown**: 50 blocks (~1.5 min on Polygon) between discoveries.
  Legitimate players spend 5-10 minutes per dungeon, so this is invisible to
  honest play but makes spam expensive and slow.
- **Provisional segments**: A discovered segment is provisional until the
  discoverer completes a valid run. If the run times out or fails validation,
  the segment is pruned from the world graph entirely (segment, gates, links,
  and the segment's visits all deleted), releasing its world coordinate.
- **Gas cost**: Each discovery is an on-chain transaction. Spamming costs real
  money.

**Status**: Implemented. E2E tested.

---

### 3. Channel Griefing (Blocking Segments)

**Attack**: Player enters a channel on a segment they just discovered and
never completes it, holding the coordinate: while the run is open the
segment stays provisional, so nobody else can claim that cell or enter it.

**Mitigations**:

- **Solo channel timeout**: 200 blocks (~6 minutes). If a run on a
  **provisional** segment isn't settled within this window, the visit is
  force-settled with no rewards (the run's loot/xp is not banked), the
  segment is pruned, and the player is stepped back one segment. A timeout is
  penalty-free (no death, no HP/gold loss) — it is a disconnect, not a death.
  Runs on **confirmed** segments are not force-settled at all (no coordinate
  to release): the visit stays active so the player resumes on reconnect.
- **No segment-level lock to grief**: runs are instances, not territory.
  A segment is never closed by someone running it — two soloists, two
  parties, or any mix can run the same confirmed segment at once, each in
  their own replayed run. Only the provisional coordinate claim is
  exclusive, and the timeout above releases it.
- **Immediate prune on forfeit**: A settlement with `survived=false` (a
  voluntary bail as well as a force-settle) prunes the provisional segment
  right away rather than waiting for the ~300-block time-based pruner. That
  closes the "re-enter forever to hold a coordinate" path: the griefer has to
  re-discover the cell, and the discovery cooldown applies again.
- **Co-op abandonment**: a partner who vanishes mid-run cannot strand the
  survivor. Participants send checkpoint confirms (`sc` with `n`) during the
  run; once every other participant's latest confirm is at least
  ABANDON_WINDOW_BLOCKS (20) old, the survivor may settle from that
  checkpoint plus a solo continuation (`s` with `solo_from`). The absent
  partner is banked as a forfeit; the survivor still has to reach a gate.
  See `SPEC_multiplayer_coop.md` section 11.

**Status**: Implemented. E2E tested (solo timeout at 200 blocks); co-op
abandonment unit tested.

---

### 4. Cross-Instance Replay

**Attack**: Submit moves from one game instance to another (different
deployment on the same chain, or different chain entirely).

**Mitigations**:

- **dungeon_id**: Each game instance has a unique `--dungeon_id` mixed into
  all segment seeds. Different dungeon IDs → different dungeon layouts →
  action replays fail verification.
- **Chain isolation**: Different EVM chains have different XayaAccounts
  contracts. Transactions can't cross chains.
- **Segment seeds from txid**: Each segment's seed includes the transaction
  hash, which is unique per chain and per deployment.

**Status**: Implemented.

---

### 5. Provisional Segment Travel Race

**Attack**: Alice discovers a provisional segment. Bob travels to it before
Alice completes her run. Alice's run fails/times out → segment is pruned.
Bob is now stranded at a non-existent segment.

**Mitigations**:

- **Block travel to provisional segments**: Players cannot travel to a segment
  that hasn't been validated yet. The `"t"` move checks that the destination
  segment is confirmed (not provisional); the hub has no `segments` row and so
  always reads as confirmed.
- **Discoverer exclusivity**: Only the discoverer can be in the provisional
  segment. Others must wait for confirmation.

**Status**: Implemented. E2E tested.

---

### 6. Front-Running Segment Discovery

**Attack**: Alice broadcasts a discover transaction. Bob sees it in the
mempool and submits his own discover in the same direction, hoping his gets
mined first.

**Mitigations**:

- **Transaction ordering**: On EVM chains, transaction ordering within a block
  is determined by the block producer (typically by gas price). This is a
  general blockchain problem, not specific to our game.
- **Different seeds**: Even if both discover the same direction, each gets a
  different seed (from their txid), producing a different dungeon.
- **Direction locking**: The `segment_links` table prevents duplicate links.
  The first transaction to be processed wins; the second is rejected.
- **Cell locking**: Discovery also rejects a move whose target world
  coordinate already holds a segment, so the cell cannot be claimed twice
  even when the two discoverers approach it from different directions.

**Status**: Partially mitigated by existing checks. Full front-running
protection would require commit-reveal or similar schemes.

---

### 7. Modified Frontend (Fabricated Stats)

**Attack**: Player fabricates HP, stats, or equipment values to make their
character stronger during dungeon play.

**Mitigations**:

- **Stats read from on-chain state**: The GSP's `ProcessExitChannel` reads
  the player's stats via `ComputePlayerStats(db, name)`, HP from the
  `players` table, and potions from the `inventory` table. The player's
  submission contains only actions and claimed results — stats are never
  taken from the player's input.
- **HP derived from constitution**: HP = 50 + constitution * 5. Constitution
  can only increase via `"as"` (allocate stat) moves which require stat
  points earned from leveling. No move allows direct HP manipulation.
- **Equipment bonuses from on-chain inventory**: `ComputePlayerStats` reads
  equipped items from the `inventory` table and sums their stat bonuses.
  Players can't equip items they don't own.
- **All stat mutations are GSP-side**: Every move that changes HP, stats, or
  inventory is processed by the GSP from validated inputs. The player never
  submits raw stat values.

**Status**: Secure by design. No move allows direct stat/HP manipulation.

---

### 8. Modified Frontend (Map Reveal)

**Attack**: Player modifies the frontend to reveal the full map (ignoring FOV),
see through walls, or show monster positions.

**Mitigations**:

- **Not a real threat**: The dungeon is generated from a known seed. A
  determined player could always regenerate the full map from the seed.
  FOV is a gameplay experience feature, not a security boundary.
- **Anti-cheat is server-side**: All results are verified by action replay.
  Seeing the map doesn't let you fabricate results.

**Status**: Accepted risk. FOV is cosmetic, not security.

---

### 9. Transaction Spam / Denial of Service

**Attack**: Flood the chain with invalid moves to slow down the GSP or
bloat the database.

**Mitigations**:

- **Gas cost**: Every transaction costs gas. Spamming is expensive.
- **Move validation**: Invalid moves are rejected early in the parser
  (HandleOperation) before any database writes. Minimal processing cost.
- **Existing chain protections**: EVM chains have block gas limits that
  naturally throttle transaction volume.

**Status**: Mitigated by blockchain economics and early validation.

---

### 10. Inventory Manipulation

**Attack**: Exploit the channel exit to add items beyond the inventory limit,
or duplicate items.

**Mitigations**:

- **Inventory limit (MAX_INVENTORY=50)**: Enforced on channel exit and
  settlement, counting **bag slots only** (equipped gear never consumes bag
  capacity). Excess loot beyond the cap is dropped; the frontend shows a
  bag-full warning so an at-cap drop is never silent.
- **Replay verification**: Loot comes from the replay, not from claims.
  Can't fabricate items that the replay didn't produce.
- **Item consumption tracking**: Potions used during the dungeon session
  are consumed from the starting inventory. The replay tracks this.
- **Mid-run equip/unequip is a replayed action**: Equipping already-banked
  gear during a run is recorded in the action proof and replayed at the same
  index, so its stat effect is verified like any pickup or potion action.
  Only already-settled loot is equippable — this-run pickups are
  auto-rejected — so a player can't fabricate a mid-run loadout the replay
  didn't produce.

**Status**: Implemented.

---

### 11. Block Timing Attacks

**Attack**: Manipulate block timestamps to affect randomness or timeouts.

**Mitigations**:

- **Block-based timeouts**: All timeouts use block counts, not timestamps.
  Block counts are monotonically increasing and consensus-agreed.
- **Seed from txid**: Random seeds come from transaction hashes, not
  timestamps. Miners can't predict transaction hashes.

**Status**: Mitigated by design.

---

### 12. Input Validation Attacks

**Attack**: Submit malformed or boundary-case moves to corrupt state
or crash the GSP.

**Vectors tested**:

- Allocate stat with 0 stat_points → rejected
- Invalid stat name ("hacking") → rejected
- Use item not in inventory → rejected
- Equip to invalid slot name → rejected
- Equip nonexistent rowid → rejected
- Equip another player's item rowid → rejected
- Register an already-registered player → rejected
- Register a name outside `A-Z a-z 0-9 _ - .` or longer than 32 bytes → rejected
- Multi-action move (two actions in one tx) → rejected
- Garbage move data (non-JSON-object) → rejected gracefully
- Empty move object → rejected

**Mitigations**: HandleX functions in moveparser.cpp validate every field
before calling ProcessX. Invalid moves are logged and silently dropped.
No state changes occur.

**Status**: Implemented. All vectors E2E tested.

---

### 12a. Hostile Player Names

**Attack**: The chain accepts almost any string as a name (any codepoint
from U+0020 up). A player registers a name that is HTML
(`<img src=x onerror=...>`), so that any client drawing it in a lobby, a
duel offer or a log runs the attacker's script in the victim's browser,
with the victim's session. Or they register a name that reads as someone
else's, using a look-alike letter, a zero-width character or a
right-to-left override, and open staked duels as that player.

**Mitigation**: `IsValidPlayerName` (`moveparser.cpp`) gates the `r`
move: a name is 1 to 32 bytes of ASCII letters, digits, `_`, `-` and `.`,
checked on bytes so every multi-byte sequence is refused. Every other
move requires a registered player, so a name that fails can do nothing
in the game and never appears in any RPC output. The frontend also
escapes every outside string where it is drawn and tests that with
markup payloads (`npm run e2e:hostile`), because a client should not
trust the GSP it is pointed at either.

**Not covered**: ASCII look-alikes (`l` and `I`, `0` and `O`) are still
distinct names. A chain that already holds players registered under the
old rule keeps them; the rule is only applied when a name registers, so
replaying such a chain from genesis with this GSP gives a different
state. Reset genesis when deploying it.

### 13. State Boundary Violations

**Attack**: Perform actions that should be blocked in the player's
current state (in channel, dead, at wrong segment).

**Vectors tested**:

- Travel while in channel → rejected
- Discover while in channel → rejected
- Equip while in channel → rejected
- Use item while in channel → rejected
- Exit channel when not in one → rejected
- Travel with 0 HP → rejected
- Enter channel with 0 HP → rejected

**Mitigations**: Each HandleX function checks the relevant state
preconditions (PlayerInChannel, HP > 0, correct segment, etc.)
before processing. The same freeze covers co-op visits: `as`, `ui`, `eq`,
`uq` and `di` are refused while the player is a participant of any open or
active visit (PlayerInActiveVisit), because the settlement replay runs
against the on-chain stats and inventory as they stand at settle time and
a mid-visit change would desync the verified run (unit tested).

**Status**: Implemented. All vectors E2E tested.

---

## Constants

| Parameter | Value | Purpose |
|-----------|-------|---------|
| VISIT_OPEN_TIMEOUT | 100 blocks | Open visits expire |
| VISIT_ACTIVE_TIMEOUT | 1000 blocks | Active visit force-settle |
| SOLO_VISIT_ACTIVE_TIMEOUT | 200 blocks | Solo channel timeout |
| ABANDON_WINDOW_BLOCKS | 20 blocks | Co-op: a partner's checkpoint must be this old before the survivor may settle alone |
| DUEL_ABANDON_TIMEOUT | 1000 blocks | Duel: blocks of silence (since the last checkpoint, else activation) before an active duel is voided and both stakes refunded |
| DUEL_XP_BASE | 20 XP per loser level | Duel: XP the winner gains; the loser gains nothing |
| DUEL_RAKE_PERCENT | 0% | Protocol rake on a duel pot (burned when non-zero); outside the replay |
| SURVIVAL_HEAL_PERCENT | 30% of max HP | Heal on a surviving settlement, scaled down below 3/4 segment clearance; no heal for a duel win |
| DISCOVERY_COOLDOWN | 50 blocks | Between segment discoveries |
| MAX_INVENTORY | 50 | Inventory size limit (bag slots only) |
| ENCOUNTER_CHANCE | 20% | Random encounters during travel |

---

## E2E Adversarial Test Suite

`devnet/adversarial_test.py`: 64 checks across 11 categories, run against a
full devnet stack (anvil + Xaya X + rogueliked).

| Category | Tests | Description |
|----------|-------|-------------|
| 1. Fabricated Results | 9 | Fake XP, gold, survival, mismatched replay, negative values |
| 2. World Map Pollution | 3 | Cooldown enforcement, discovery after cooldown, provisional existence |
| 3. Channel Griefing | 6 | Double entry blocked; past the 200-block solo timeout an idle run on a *confirmed* segment is deliberately left alone (player keeps position, no death penalty) |
| 4. Cross-Player | 4 | Exit another's visit, equip another's item, unregistered player |
| 5. Provisional Segments | 6 | Travel to provisional, non-discoverer entry, discoverer privilege, post-confirm access |
| 6. Input Validation | 10 | Invalid stats, items, slots, rowids, duplicates, garbage data |
| 7. State Boundaries | 6 | Actions while in channel, exit when not in channel; the two 0-HP checks run only if the test player is at 0 HP, which it no longer is |
| 8. Spam Resilience | 2 | 20 rapid invalid moves, wrong game ID |
| 9. Free Transit | 4 | Transit between confirmed segments; frontier crossing still requires a settled run |
| 10. Duel Settlement | 6 | Wrong winner, forged commitment, action not matching its commitment, each with the other side's consent on file; then the honest settle banks the pot |
| 11. Fog Duel Settlement | 8 | `fog` on a co-op visit, a string or numeric `fog`; a fog duel settled with the log of the same duel fought open (a client that ignored the flag: refused as undecided under fog rules), the wrong winner over an honest fog log; then the honest fog settle banks the pot |
| **Total** | **64** | All passing |

Run with:
```bash
source ~/Explore/xayax/.venv/bin/activate
python3 devnet/adversarial_test.py
```

---

## Future Considerations

- **Multi-player channels**: Co-op settlement is implemented as mutual
  consent plus full replay: every other participant confirms the merged
  action log by hash (`sc` move) before a settle (`s`) executes, and the
  GSP replays the log on the shared N-player engine and verifies every
  participant's claims before banking anything, all-or-nothing
  (`docs/SPEC_multiplayer_coop.md` section 7). Real-time state signing and
  dispute resolution during live play (the OpenChannel framework from
  libxayagame) remain future work.
- **VRF-based loot**: Verifiable Random Function for private loot generation
  that's provably fair but hidden until revealed.
- **PvP (duels)**: Implemented for 1v1 (Phase 4a backend,
  `docs/SPEC_multiplayer_pvp.md`). Hostility is on-chain state
  (`visits.mode = 'duel'`), never a player's claim; stakes sit in escrow on
  the visit and only settlement moves them, with the winner recomputed from
  the replay rather than trusted from the claim. Each round is
  commit-reveal, so neither duellist sees the other's choice first, and the
  session RNG is reseeded per round from both revealed salts so neither can
  read ahead. A duellist who stops revealing loses through the co-op
  abandonment machinery; a duel neither side can settle is voided after
  `DUEL_ABANDON_TIMEOUT` blocks of silence and both stakes refunded, so
  escrow cannot be locked up by walking away. Still open: free-for-all
  parties above 2 (the per-round reseed skips inactive participants, so the
  active set shapes the seed material), and fog of war between duellists
  (Phase 4b).
- **Boss instances**: Inside channels, require careful design around
  state agreement between multiple parties.
- **Economic attacks**: Gold inflation, market manipulation, item duplication.
  Need economic modeling before deploying with real value.
- **Front-running protection**: Two players discovering same direction in
  same block. Existing direction-locking prevents duplicate links, but
  commit-reveal would add stronger guarantees.
- **Cross-instance replay**: Tested via dungeon_id design but not E2E tested
  (would require two separate GSP instances). Architecturally sound —
  different dungeon_id → different seeds → replay fails verification.
