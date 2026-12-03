# Xaya Roguelike

A blockchain roguelike built on the [Xaya](https://xaya.io) game framework, targeting EVM chains (Polygon) via the Xaya X bridge. Players explore a persistent dungeon world where characters, inventory, and progression are stored on-chain, while real-time dungeon gameplay happens in off-chain game channels with cryptographic verification.

> **This repo** is the C++ backend (the on-chain Game State Processor). The browser client lives in the companion repo: **[xaya-roguelike-frontend](https://github.com/EdwardAThomson/xaya-roguelike-frontend)**. The two must stay in lockstep on the deterministic dungeon/combat code (byte-for-byte parity).

## How it works

- **On-chain overworld**: Players register, discover dungeon segments, travel between them, manage inventory, and equip items. The world map is a permanent graph of interconnected dungeon segments discovered by players.
- **Off-chain dungeon channels**: When a player enters a dungeon segment, a solo game channel opens. The dungeon session (movement, combat, items, monsters) runs locally in real-time. On exit, the player submits an action replay proof that the GSP verifies deterministically.
- **Deterministic generation**: Dungeon layouts, monster placement, and item spawns are fully deterministic from a seed. The same seed produces the exact same dungeon in both the C++ backend and the TypeScript frontend.

## Architecture

```
Polygon / Anvil (EVM)
        |
    Xaya X (bridge)
        |
    rogueliked (GSP)          -- on-chain game state processor
        |
   JSON-RPC API
    /       \
Browser      AI Player        -- clients
Frontend     (ai_player.py)
```

The **GSP** (Game State Processor) is the authoritative game logic. It reads moves from the blockchain, processes them, and maintains the SQLite game database. Clients connect via JSON-RPC to read state and submit moves.

## Project structure

```
CMakeLists.txt          Build system (FetchContent for deps)
main.cpp                GSP daemon entry point
logic.cpp/hpp           RoguelikeLogic (extends ChannelGame)
moveprocessor.cpp/hpp   Processes all 16 on-chain move types
moveparser.cpp/hpp      JSON move validation and parsing
statejson.cpp/hpp       State JSON extraction for RPC
rpcserver.cpp/hpp       Custom JSON-RPC methods
dungeon.cpp/hpp         Deterministic dungeon generation (80x40 grid)
dungeongame.cpp/hpp     Dungeon gameplay engine (combat, AI, items)
combat.cpp/hpp          Attack/defense/crit/dodge math (incl. player vs player)
rules.hpp               Rules/banking versions for the client handshake
monsters.cpp/hpp        12 monster types scaled by depth
items.cpp/hpp           31 item definitions with real stats
pending.cpp/hpp         Pending move tracking
schema.sql              SQLite schema (players, segments, visits, etc.)
play.cpp                Standalone dungeon play binary (JSON stdin/stdout)
channelboard.cpp/hpp    Channel framework integration (BoardRules)
proto/                  Protobuf definitions for channel state
rpc-stubs/              JSON-RPC stub definitions
tests/                  Unit tests (317 tests)
devnet/                 Local development scripts
docs/                   Setup guide, security docs, segment lifecycle
```

## Building

### Prerequisites

See [docs/SETUP.md](docs/SETUP.md) for full system package list. Key dependencies:

- CMake 3.14+
- C++17 compiler
- libxayagame, libxayautil, gamechannel (built from source and found via pkg-config; optional, only the `rogueliked` daemon needs them)
- SQLite3, protobuf, glog, jsoncpp, ZeroMQ, libmicrohttpd

### Compile

```bash
cmake -B build
cmake --build build -j$(nproc)
```

This produces:
- `build/rogueliked` -- the GSP daemon
- `build/roguelike-play` -- standalone dungeon play binary
- `build/roguelike_tests` -- unit test runner

### Run tests

```bash
cd build && ctest --output-on-failure
```

## Running

### Local devnet (for development)

The devnet scripts start a full local stack: Anvil (EVM node) + Xaya X (bridge) + rogueliked (GSP).

```bash
# Prerequisites: Foundry (anvil), Xaya X (xayax-eth), Python xayax package
source ~/Explore/xayax/.venv/bin/activate

# Run smoke tests (starts stack, runs 9 tests ending in a staked duel and a fog duel, tears down)
python3 devnet/smoke_test.py

# Run persistent devnet with move proxy for frontend development
python3 devnet/frontend_devnet.py
```

The frontend devnet prints connection info:
```
GSP RPC:     http://localhost:<port>
Move Proxy:  http://localhost:18380
```

### Production

```bash
./build/rogueliked \
  --xaya_rpc_url=<xaya-x-rpc-url> \
  --xaya_rpc_protocol=2 \
  --game_rpc_port=18332 \
  --datadir=/path/to/data \
  --genesis_height=<height> \
  --genesis_hash=<hash> \
  --dungeon_id=<world-id> \
  --pending_moves
```

Pass a `--dungeon_id` unique to the world: segment seeds are
`"<dungeon_id>:<txid>"`, so without one a seed is just the transaction hash
and two chains that saw the same transaction generate the same dungeon (and
a client's per-seed caches carry across worlds). `devnet/frontend_devnet.py`
uses its per-run basedir suffix for this.

### Hosted sandbox demo

To share a playable demo on one URL (no wallet, shared ephemeral world),
host the full stack behind a single TLS origin: the move proxy serves moves
and relays read-only GSP calls, while anvil, xayax, and the GSP RPC stay on
localhost. See `docs/DEPLOY.md` for the setup (Caddy behind a Cloudflare
Tunnel, run under systemd either natively or as a container). The frontend
auto-selects same-origin endpoints when served from a real domain.

## Game moves

All moves are JSON objects submitted as Xaya name updates under game ID `"rog"`.

**A segment is named by its world coordinate**, `{"x": X, "y": Y}`, everywhere:
in moves, in the RPC output and in the database. There is no segment id. The
hub is `(0, 0)`. Visits still carry an integer `id` — a visit is a session, not
a place, and several happen on the same segment over time.

| Move | Format | Description |
|------|--------|-------------|
| Register | `{"r": {}}` | Create a new player. The name must be 1 to 32 characters of `A-Z a-z 0-9 _ - .`; any other name is ignored |
| Discover | `{"d": {"depth": N, "dir": "east"}}` | Claim the neighbouring cell through that gate (`dir` required; `depth` is ignored, the GSP derives it from the coordinate) |
| Travel | `{"t": {"dir": "east"}}` | Move to adjacent segment |
| Enter Channel | `{"ec": {"x": X, "y": Y}}` | Start a dungeon session on the segment at that coordinate |
| Exit Channel | `{"xc": {"id": N, "results": {...}, "actions": [...]}}` | Submit dungeon results with replay proof (`id` is the visit id) |
| Gate-Walk | `{"gw": {"dir": "east", "settlement": {...}}}` | Settle the current run and step through a gate in one move (omit `settlement` and set `"transit": true` to cross freely between confirmed segments) |
| Use Item | `{"ui": {"item": "health_potion"}}` | Use a consumable |
| Equip | `{"eq": {"rowid": N, "slot": "weapon"}}` | Equip an item |
| Unequip | `{"uq": {"rowid": N}}` | Unequip to bag |
| Discard | `{"di": {"rowid": N}}` | Permanently destroy a bag item |
| Allocate Stat | `{"as": {"stat": "strength"}}` | Spend a stat point |

The parser accepts five more keys, which drive the multi-participant
(co-op) visit flow: `v` (open a visit on the confirmed segment through one
of your own gates, `{"dir": D}`, carrying a `settlement` when you walk out
of a run to do it, and `{"mode": "duel", "stake": G}` to make it a 1v1
duel with G gold of yours in escrow; an optional `stake_items` array of
bag rowids stakes items too, each worth `value` times quantity; an optional
`min_stake` no greater than the host's total (gold plus items) sets the
least a challenger may put up, and defaults to that total; an optional
boolean `fog`, accepted as `true` only with `"mode": "duel"`, opens a fog
duel (`docs/SPEC_psi_fog_duels.md`), stored on the visit and shown as
`fog` by `listvisits` and `getvisitinfo`; the GSP replays it under the
fog rules, with a clean arena and hidden rounds, while the client side
that plays one is not built yet; a co-op `v` is active at once, with the
host playing alone until someone walks in), `j` (join
one you are adjacent to, same shape; a duel activates when full, while a
co-op `j` against an active run walks in at the host's next checkpoint,
`docs/SPEC_multiplayer_coop.md` section 12, shown per name under
`joined_at` in `getvisitinfo`; joining a duel escrows your own `stake` and `stake_items`, whose total must
be affordable and at least the host's `min_stake`, the gold defaulting to
the host's gold stake; the join is refused unless both sides have bag room
for what the other put up; the pot is the sum of both gold stakes and the
winner also takes every staked row), `lv` (leave an open visit, or a co-op
run you have joined but not yet walked into; the host leaving an open visit
cancels it for everyone and refunds a duel's escrow), `sc` (settle-confirm: consent
to the first `n` actions of the merged log by their canonical hash, sent as
periodic checkpoints and once for the whole log at the end) and `s` (settle:
the merged log plus per-participant claims, executed only when every other
participant has a matching `sc` on file and a full multi-party replay
verifies every claim; with `solo_from`, an abandonment settle from a
partner's stale checkpoint; a duel's claims also carry
`"duel": "won" | "lost"`, recomputed from the replay; see
`docs/SPEC_multiplayer_coop.md` and `docs/SPEC_multiplayer_pvp.md`). In all
three settlement moves (`xc`, `gw`, `s`) the `actions` proof may be the
JSON array or the compact string encoding of `docs/STRATEGY_action_proofs.md`. The solo game uses
`ec`/`xc`/`gw` instead. Every active visit carries a `run_salt`
(`getvisitinfo`, and `active_visit` in `getplayerinfo`): its id and the hash
of the block it went active in. The client's engine must seed the run's
monsters and loot with it, so every visit to a segment is freshly
populated over the segment's unchanging map. While any visit is open or active (a solo channel or
a co-op visit), `as`, `ui`, `eq`, `uq` and `di` are refused: the settlement
replay runs with the on-chain stats and inventory as they are at settle
time, so changing them mid-visit would desync the verified run. An item
in duel escrow is refused by all four inventory handlers until the duel
settles or is voided.

## Frontend

The browser frontend lives in a separate repository: `~/Projects/xaya-roguelike-frontend/`

It connects to the GSP via JSON-RPC, displays the overworld segment map, and runs dungeon sessions locally with on-chain settlement.

### Version handshake

Because the frontend reimplements the engine to play a run locally, the two
sides can disagree about the rules — and that disagreement does **not**
surface when the client connects. It surfaces after the player has played a
whole run, when the settle move is rejected because the replay disagreed,
with the reason in a GSP log line the player never sees.

`getcurrentstate` therefore carries a `version` object (`rules.hpp`):

```json
"version": { "rules": 4, "banking": 5 }
```

- **`rules`** covers everything the REPLAY depends on: draws, actions, seed
  derivation, round structure, the canonical and compact encodings, the duel
  commitment preimage. A client whose build does not match this **exactly**
  must refuse to start a run and say why — "newer" is not "compatible",
  because any difference makes the run unverifiable.
- **`banking`** covers what settlement awards: reward pools, the duel pot and
  XP, the survival heal, death penalties, timeouts. The client's engine is
  unaffected, so a mismatch is **not** a reason to block play — but the HUD
  projects these numbers, and a projection that quietly disagrees with the
  chain is worse than none. On a mismatch, keep playing and stop predicting.

Check it in the lobby, before a run starts: that is the whole point. Failing
there costs nobody anything; failing at settlement costs a player their run.

## Security

- **Action replay verification**: Dungeon results are verified by replaying the full action sequence on-chain
- **Provisional segments**: New segments require discoverer to complete a channel run before becoming permanent
- **Discovery cooldown**: 50 blocks between discoveries to prevent world map spam
- **Deterministic RNG**: MT19937 seeded from SHA-256, identical across C++ and TypeScript
- **Version handshake**: `getcurrentstate` exposes the rules and banking versions so a client detects a rules mismatch in the lobby rather than losing a played run at settlement (see Frontend above)

See [docs/SECURITY_Attack_and_Mitigations.md](docs/SECURITY_Attack_and_Mitigations.md) for detailed attack vector analysis.

## Documentation

- [PLAN.md](PLAN.md) -- Full development plan and phase status
- [docs/SETUP.md](docs/SETUP.md) -- Development environment setup
- [docs/SECURITY_Attack_and_Mitigations.md](docs/SECURITY_Attack_and_Mitigations.md) -- Attack vectors and mitigations
- [docs/segment-lifecycle.md](docs/segment-lifecycle.md) -- Segment discovery and lifecycle
