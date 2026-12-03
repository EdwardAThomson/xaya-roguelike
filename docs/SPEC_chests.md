# Treasure chests (layer 1: public chests)

Status: layer 1 built (phase C of the VRF loot plan). Layers 2 (VRF
contents) and 3 (sealed-slot trading) are specified in outline in section
9 and are not built. This document supersedes
`docs/VRF_PRIVATE_LOOT_INTEGRATION.md` (July 2026), which is kept for its
history.

## 1. What a chest is

A chest is a marked floor tile in a run. Each participant of a solo or
co-op run gets one to three of their own, placed at least
`CHEST_MIN_DIST` (15) walking steps from where they walked in. Stepping
on your own chest's tile opens it; if you then leave the run through a
gate (the run is banked as survived), the item inside is added to your bag
with the rest of the run's loot. Die, or get abandoned, and it is lost like
everything else you found.

Chests exist for two reasons:

- They are something to go and find. A run that walks straight back out of
  a confirmed segment is still banked as survived, so a reward that is
  gated only on survival is free. A chest is not: the replay has to show
  you reached it, and it is never inside the area cleared around the entry.
- They are where the later layers hang their private contents and trading.
  Layer 1 fixes the positions, counts and the item table that layers 2 and
  3 reuse.

Chests never enter the replay. They are not obstacles, not ground items,
and never draw from the session MT19937; the travel action does not stop
on them. Every pinned replay fixture is therefore unchanged, and so is
`RULES_VERSION`. What settlement awards changes, so `BANKING_VERSION`
moves to 6 (section 8).

Duels have no chests: hunting them would distort the fight, and the arena
of a fog duel is clean by design.

## 2. The anchor

Everything about a participant's chests derives from one value, fixed when
the move that puts them into the visit is processed:

```
chest_anchor = SHA256Hex("rog-chest-anchor-v1\n" || visitId || "\n"
                         || name || "\n" || txid || "\n" || blockHash)
```

`visitId` is decimal, `name` the Xaya name, `txid` the move's `txid` (or
`mvid`, whichever the GSP was given, the same string `d` and `t` already
use; empty if the move carried neither), and `blockHash` the hash of the
block the move is in. `SHA256Hex` is lowercase hex.

The block hash is unknown when the player signs, so nobody can grind txids
for a good layout or a good item. On EVM, Xaya X sets the block hash (and
`rngseed`) from the chain's own block hash. The visit id and name keep two
anchors distinct even where the txid is empty (unit tests, the knock-back
run below).

It is stored in `visit_participants.chest_anchor` (TEXT, NULL = no
chests). It is written by every move that adds a participant to a solo or
co-op visit:

| Move | Visit |
|---|---|
| `ec` | the new solo visit |
| `gw` (entering half) | the new solo visit in the target segment |
| `v` with mode `coop` | the host's row in the new co-op visit |
| `j` into a co-op visit | the joiner's row; for a join in progress (SPEC_multiplayer_coop.md section 12) this is the `j` move's own block, not the later block where the host's checkpoint pins `joined_at_action` |
| death knock-back | the fresh solo run `RespawnAfterDeath` opens in the previous segment; its txid is that of the move whose settlement killed the player |

A `v` or `j` into a duel never writes one. Neither does any move processed
below the network's chest activation height (section 7), so the column
also records whether the layer was on when that participant walked in.
Settlement looks only at the column, never at the flag, so a visit that
straddles the activation height is decided by its entry, consistently on
every node.

## 3. Where the chests are

Given the anchor, the segment's dungeon (the same constrained map the
replay builds) and the participant's entry direction:

1. **Entry point.** The tile the engine anchors the participant at before
   any ring scan or spacing moves them: one tile inside the gate they
   walked in through, or the centre of the first room for an empty entry
   direction (`EntryPoint` in dungeongame.hpp; `PlayerState.anchorX/Y`).
   It depends on the map and the direction only, so a late joiner's chests
   are known before they walk in.
2. **Distances.** Breadth-first over Floor tiles from the entry point,
   8-connected, exactly as the duel spacing walk (`PlaceAlongWayIn`): gate
   and wall tiles neither pass nor qualify; the entry point is the start
   whatever its tile.
3. **Candidates.** Every Floor tile with distance at least
   `CHEST_MIN_DIST = 15`, in row-major order (y, then x).
4. **Count.** `n = 1 + (byte[31] of SHA256("rog-chest-count-v1\n" ||
   anchor)) mod 3`, capped at the number of candidates. A map with no
   candidate has no chests.
5. **Position k** (k = 0 .. n-1). `h = SHA256Hex("rog-chest-pos-v1\n" ||
   anchor || "\n" || k)`; `r = Lemire(u32(h), |candidates|)`; chest k is
   `candidates[r]`, which is then removed from the list (order of the rest
   kept), so a participant's chests never share a tile.

`u32(h)` is the first four bytes of the digest as a big-endian integer
(`parseInt(h.slice(0, 8), 16)`), and `Lemire(x, n) = (uint64(x) * n) >>
32`, the reduction `rng.ts` uses. No MT19937 and no floating point
anywhere.

Two participants' chests may share a tile. Each chest still belongs to one
participant: only its owner opens it.

## 4. What is inside

```
item_k = LootMap(SHA256Hex("rog-chest-item-v1\n" || anchor || "\n" || k), depth)
```

`LootMap(h, depth)` walks the item table (`GetAllItems`, in table order)
and keeps:

- every `weapon`, `armor` and `accessory` with `value <= 50 + 25 * depth`,
- and `greater_health_potion`.

Each kept item weighs its `value`. With `W` the total weight, `r =
Lemire(u32(h), W)`, and the item is the first whose running weight sum
exceeds `r`. So chests only ever hold existing `ItemDef`s, with no new
stats or affixes (they would feed the replay and need a `RULES_VERSION`
bump), deeper segments unlock dearer items, and dear items are drawn more
often than cheap ones. The ceiling sits a little above the floor-loot rule
(`depth * 20 + 30`), so a chest at depth 1 can hold what the floor only
offers at depth 2.

## 5. Opening a chest

A chest is opened when its owner stands on its tile at any point of the
run while active, however they got there: a move, every tile a `travel`
crosses, a co-op swap, or the placement when they walk in. The engine
keeps, per participant, the set of tiles they have stood on
(`DungeonGame::HasVisited`). It reads positions and draws nothing; the
frontend engine keeps the same record. There is no "open" action and the
log format is unchanged.

## 6. Payout at settlement

After a settlement's replay verifies (`xc`, the settlement inside `gw`,
`v` and `j`, and the multiplayer `s`, including an abandonment settle with
`solo_from`), for each participant who walked in and has an anchor:

- recompute their chests (section 3 and 4) on the replay's map;
- a chest counts if the replay's visited record has its tile for that
  participant;
- if the participant is banked as survived, each counted chest adds one
  of its item to the run's loot. It goes through exactly the path floor
  loot does: a `loot_claims` row, stack merge for stackables, one row per
  piece of gear, dropped (and logged) if the bag is full. It also writes a
  `chest_claims` row `(visit_id, name, idx, x, y, item_id)` as
  provenance.

Nothing is claimed by the client: the settle move's `results` are
unchanged and are checked exactly as before. A timeout or forced settle has
no replay and pays no chest.

## 7. Deployment switch

Chests are a network parameter, like `--genesis_height` and
`--genesis_hash`. Every node of one network must use the same value or
they will disagree on state.

- `--chests_height=N` (default 0): chest anchors are written for moves at
  height N and above. A negative value means never. Turning chests on for
  a running network at a future height needs no genesis reset.
- `getcurrentstate` carries
  `features: {chests, chests_height, vrf_loot, sealed_trade}`: `chests`
  is whether this network has the layer at all, `chests_height` the block
  it applies from (null for never; compare with the state's `height`), and
  the other two are always false until those layers exist.

## 8. RPC and versions

- `getplayerinfo`: `active_visit.chest_anchor` (absent when none).
- `getvisitinfo`: `chest_anchors: {name: hex}` for every participant who
  has one, and `chests: {name: [{i, x, y, item}]}` once settled, from
  `chest_claims`.
- `BANKING_VERSION` 6. `RULES_VERSION` stays 4.

A client never needs the anchor to play a run that settles. It needs it
only to draw the chests and project the payout, which is why a client
whose banking version differs keeps playing and stops projecting.

## 9. Later layers (not built)

These reuse the anchor, positions, count and `LootMap` above unchanged;
they are switched per deployment by `--vrf_loot_height` and
`--sealed_trade_height`, off by default.

- **Layer 2, VRF contents.** With a registered key active strictly before
  the entry block, chest k's contents become
  `LootMap(SHA256("rog-chest-vrf-v1" || ECVRF_prove(sk, anchor || k)),
  depth)`: the same table, private until revealed with a proof (`vk` and
  `rv` moves, `chest_slots`).
- **Layer 3, sealed-slot trading.** An unrevealed slot can change owner
  on chain (`st`, `sa`), with the proof passed privately to the buyer.

See the VRF loot plan for their moves, tables and attacks.

## 10. Fixtures

`tests/chest_parity_tests.cpp` prints `PARITY-CHEST` lines that the
frontend's `npm test` (`runChestVectors` in `src/game/parity_test.ts`)
must reproduce byte for byte:

- `PARITY-CHEST-LOOT`: `LootMap` over fixed digests at depths 1 to 6;
- `PARITY-CHEST-LAYOUT`: count, tiles and items for fixed anchors on a
  fixed segment, for a centre entry and for each gate;
- `PARITY-CHEST-VISITED`: the visited record of a scripted solo run with
  moves and travels, as a count and a digest of the row-major bitmap.

## 11. Attacks

| Attack | Answer |
|---|---|
| Grind txids for good chests | The anchor mixes in the block hash, unknown at signing |
| Walk straight back out and collect | Chests sit beyond the cleared zone and must be reached in the replay |
| Claim a chest that was not reached | Nothing is claimed; the GSP derives reached chests from the replay |
| Open someone else's chest | A chest belongs to the participant whose anchor made it |
| Re-enter a segment until a good chest turns up | Each visit is a new anchor and a new risk: the run still has to be survived |
| Block producer biases the hash | Accepted: it costs far more than an item is worth |
