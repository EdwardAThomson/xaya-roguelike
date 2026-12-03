# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

A blockchain roguelike Game State Processor (GSP) built on the Xaya framework (`libxayagame`), targeting EVM chains via the Xaya X bridge. Game ID is `"rog"`. C++17. On-chain overworld (players, segments, inventory) plus off-chain dungeon sessions verified by deterministic action-replay proofs.

## Build and test

```bash
cmake -B build
cmake --build build -j$(nproc)

# All tests
cd build && ctest --output-on-failure

# Single test / suite (GoogleTest)
./build/roguelike_tests --gtest_filter='MoveProcessorTests.*'
```

The build is **dual-mode**: unit tests (`roguelike_tests`) and the standalone play binary (`roguelike-play`) build with no libxayagame dependency. The daemon (`rogueliked`) and channel support only build if libxayagame/libxayautil/gamechannel are installed and found via pkg-config. libxayagame source lives at `~/Explore/libxayagame` (`XAYAGAME_SOURCE_DIR` cache var).

## Devnet (end-to-end)

Requires Foundry (anvil) and the xayax Python venv:

```bash
source ~/Explore/xayax/.venv/bin/activate
python3 devnet/smoke_test.py        # full-stack smoke test, self-tearing-down
python3 devnet/frontend_devnet.py   # persistent stack + HTTP move proxy for the browser frontend
```

The smoke test ends with a staked duel and a fog duel, and `adversarial_test.py` tries the duel and fog duel settlement cheats; both fight the duel with `roguelike-play --duel` and share `devnet/duel.py`. Other devnet tools: `ai_player.py` / `ai_explorer.py` / `multi_ai_explorer.py` (Claude-driven players), `adversarial_test.py` (cheat attempts that must be rejected).

## Architecture

**Two layers.** Layer 1 is the on-chain GSP: moves arrive as JSON name-updates in blocks, are validated and applied to a SQLite database. Layer 2 is off-chain dungeon sessions: a player enters a channel (`ec` move), plays the dungeon locally in real time, then exits (`xc` or `gw` move) submitting claimed results **plus the full action sequence**. The GSP replays the actions deterministically (`ApplySettlementBody` in moveprocessor.cpp) and rejects the move if the replay disagrees with the claims. This replay is the anti-cheat core — see `docs/STRATEGY_action_proofs.md`.

**Duels (Phase 4a, `docs/SPEC_multiplayer_pvp.md`).** A visit with `mode = "duel"` is a hostile 1v1 with gold in escrow. It is the same engine and the same `sc`/`s` settlement as co-op, plus three things co-op does not have: each round is a **commit, then reveal, then apply** protocol so neither player sees the other's choice first; the RNG is **reseeded per round** from both revealed salts, so nobody can read ahead; and bumping a hostile participant **attacks** instead of being blocked. The winner is whoever is left when at most one participant is active — a gate exit is a concession, not an escape — and is banked as survived without reaching a gate. Duel mode is the only thing that enables any of those paths, so a co-op or solo replay is byte-identical to before it existed. Both sides are built and 4a is shipped (see ROADMAP).

**Fog duels (Phase 4b, `docs/SPEC_psi_fog_duels.md`).** A duel opened with `"fog": true` (`visits.fog`) is replayed under four extra rules, all in `dungeongame.cpp` and all inert without the flag: a clean arena (no monsters, no ground items), a spawn that walks participant 1 on until participant 0 cannot see it, **hidden rounds** (a round that starts with the duellists out of `Sees` of each other has its moves and travels walked in lockstep sub-steps and cut at the first contact, instead of applied in canonical order), and travel's opponent stop using the symmetric `Sees`. The log format is exactly 4a's. The GSP never sees a PSI flight: the private-set-intersection exchange that tells each client whether contact happened is client-only. GSP side is built; the frontend PSI module, runner and UI are not (see the spec's section 12).

**Treasure chests (layer 1, `docs/SPEC_chests.md`).** Each participant of a solo or co-op run gets 1 to 3 chests at public tiles at least 15 walking steps from their entry point, derived from a per-participant `visit_participants.chest_anchor` (SHA-256 of visit, name, txid and block hash, written by the move that put them in the visit). Standing on your chest's tile opens it; a survived settlement banks its item through the ordinary loot path. Chests never enter the replay (`chests.cpp` is pure hashing over the public map; the engine only keeps a per-participant visited record that draws nothing), so they moved `BANKING_VERSION`, not `RULES_VERSION`. Switched per network deployment by `--chests_height` (default 0 = from genesis, negative = never), reported in `getcurrentstate` as `features`. Duels have none. VRF contents and sealed-slot trading (layers 2 and 3) are not built.

**Move pipeline.** `moveparser.cpp` validates JSON shape and calls virtual `Process*` hooks; `moveprocessor.cpp` overrides them to mutate the database. Moves use single-letter keys (`r` register, `d` discover, `t` travel, `ec`/`xc` enter/exit channel, `gw` gate-walk, `ui`/`eq`/`uq` items, `as` stats — full table in README.md). `pending.cpp` mirrors a subset for mempool tracking. Segments carry no id at all (see the world model below); visit ids come from a monotonic counter persisted in `meta.next_visit_id` and threaded through `MoveProcessor`, so a pruned segment's deleted visits never free an id for reuse.

**Determinism is consensus-critical.** Dungeon generation (`dungeon.cpp`, 80×40 grid), gameplay (`dungeongame.cpp`), combat, monsters, and items must be byte-for-byte identical to the TypeScript frontend (`~/Projects/xaya-roguelike-frontend/`), which reimplements them for local play. RNG is MT19937 seeded from SHA-256. Any change to these files breaks frontend parity AND replay verification of already-settled moves on existing chains — keep both sides in sync, never introduce floating-point, locale-, or platform-dependent behavior in them. Pinned cross-language fixtures guard this: `tests/dungeon_tests.cpp` (dungeon hash), `tests/dungeongame_tests.cpp` (solo equip vector), `tests/coop_parity_tests.cpp` (2-player run, settle hash, pool split), `tests/duel_parity_tests.cpp` (fought-out duel, concession, stall, commit preimage), `tests/fog_parity_tests.cpp` (symmetric sight, fog spawn, hidden walk, a scripted fog duel, abandonment in a hidden stretch) and `tests/chest_parity_tests.cpp` (chest loot map, chest layout, visited record) print canonical lines that the frontend's `npm test` must reproduce byte-for-byte; after any engine change run both.

**World model.** `segments` are permanent map nodes (graph linked by directional gates); `visits` are temporal gameplay sessions on a segment. Newly discovered segments are provisional (`confirmed=0`) until the discoverer completes a channel run, and are pruned otherwise. Discovery has a 50-block cooldown.

**A segment IS its world coordinate.** `(world_x, world_y)` is the primary key of `segments` and the only identity a segment ever has — in moves (`ec` takes `{"x", "y"}`), in the RPC output (`{"x", "y"}` everywhere a segment is referenced), in the frontend cache (keyed by `"x,y"`), and in every foreign key (`visits.segment_x/y`, `segment_gates.segment_x/y`, `segment_links.from_x/from_y/to_x/to_y`, `players.current_x/current_y`). There is deliberately no surrogate id: an allocated integer gets reused after a provisional segment is pruned, silently repointing every cached reference at a different place. The hub is `(0, 0)` and has no row. Two consequences: a gate always leads to the neighbouring cell (nothing can disagree with the coordinate), and pruning a segment also deletes its visits, so a later segment at the same cell cannot inherit the dead one's history. `d` moves therefore require a `dir` — without one there is no cell to claim.

**Traversal model (design intent).** The world is a graph of real segments (dungeons) joined by gates; the overworld "Map" is only a meta-view, not a place you travel on. You move by walking to a gate and stepping through, and you always arrive **on the other side of that gate** (the neighbour's matching gate) — this invariant must always hold. The only thing that gates traversal is the **frontier**: stepping into unexplored territory creates a provisional segment that must be confirmed by a genuine completed run (survive to a gate), with bail = forfeit + prune (anti-grief on coordinate claims). Crossing between **already-confirmed** segments (incl. back to the hub) must be **free**: a plain transit, no survive-requirement and no penalty, landing on the other side of the gate (rewards only if a valid proof is attached). Re-entering an old, confirmed segment carries no penalty. (Status: the free-transit-between-confirmed rule is implemented; gate-walk with `"transit": true` crosses between confirmed segments with no settlement, including into an adjacent confirmed segment that has no `segment_links` row yet (the bidirectional link is created on transit). Separately, every visit is freshly populated by design: the game stream is salted with the visit's `run_salt` (its id and the hash of the block it went active in, `RunSalt` in dungeongame.hpp), while the map keeps the segment's own seed. That closes the old persistence/respawn-cooldown question.)

**Version handshake.** `rules.hpp` holds two constants that `getcurrentstate` exposes as `version: {rules, banking}`. Bump `RULES_VERSION` for anything the replay depends on (a draw, an action, a seed derivation, an encoding, the commitment preimage) — a client that does not match exactly must refuse to start a run, because its local run would be rejected at settlement after the player had already played it. Bump `BANKING_VERSION` for what settlement awards (pools, pot, XP, survival heal, penalties, timeouts) — the client's engine is unaffected, so it keeps playing but should stop projecting those numbers in its HUD. Bump exactly one, in the same commit as the change, and add a line to the history comment in `rules.hpp`.

**Schema.** Edit `schema.sql` only; CMake concatenates it with head/tail wrappers into two generated variants — one for the daemon (uses `xaya::SQLiteDatabase`) and one for tests (raw `sqlite3*`, no xaya dependency). Tests run against raw SQLite via `tests/testutils.cpp`.

**Daemon wiring.** `logic.cpp` (`RoguelikeLogic : xaya::ChannelGame`) plugs into the framework; `statejson.cpp` extracts state for the custom RPC methods in `rpcserver.cpp` (stub generated from `rpc-stubs/rog.json`); `channelboard.cpp` + `proto/` define channel board rules. Genesis is chain-agnostic via `--genesis_height`/`--genesis_hash` flags — no chain-specific code in game logic.

## Reference docs

- `PLAN.md` — phase-by-phase development history and status
- `ROADMAP.md` — shipped / next / backlog
- `docs/SETUP.md` — system package install for building the full stack
- `docs/SECURITY_Attack_and_Mitigations.md` — attack vector analysis
- `docs/segment-lifecycle.md` — segment discovery and confirmation lifecycle
- `docs/SPEC_multiplayer_coop.md` — the adopted multiplayer protocol (co-op, checkpoints, abandonment); `docs/SPEC_multiplayer_pvp.md` is the Phase 4 duel design, still a draft
