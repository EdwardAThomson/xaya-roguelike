-- Roguelike GSP Schema
-- Game ID: "rog"

-- META: world-level configuration (one row).
CREATE TABLE IF NOT EXISTS `meta` (
  `key`   TEXT PRIMARY KEY NOT NULL,
  `value` TEXT NOT NULL
);

-- PLAYERS: persistent character data.
-- Stats model matches the JS Character class.
CREATE TABLE IF NOT EXISTS `players` (
  `name`              TEXT PRIMARY KEY NOT NULL,
  `level`             INTEGER NOT NULL DEFAULT 1,
  `xp`                INTEGER NOT NULL DEFAULT 0,
  `gold`              INTEGER NOT NULL DEFAULT 0,
  `strength`          INTEGER NOT NULL DEFAULT 10,
  `dexterity`         INTEGER NOT NULL DEFAULT 10,
  `constitution`      INTEGER NOT NULL DEFAULT 10,
  `intelligence`      INTEGER NOT NULL DEFAULT 10,
  `skill_points`      INTEGER NOT NULL DEFAULT 0,
  `stat_points`       INTEGER NOT NULL DEFAULT 0,
  `registered_height` INTEGER NOT NULL,
  `kills`             INTEGER NOT NULL DEFAULT 0,
  `deaths`            INTEGER NOT NULL DEFAULT 0,
  `visits_completed`  INTEGER NOT NULL DEFAULT 0,
  `hp`                   INTEGER NOT NULL DEFAULT 100,
  `max_hp`               INTEGER NOT NULL DEFAULT 100,
  -- The segment the player is on, addressed by world coordinate.
  -- (0, 0) is the hub.
  `current_x`            INTEGER NOT NULL DEFAULT 0,
  `current_y`            INTEGER NOT NULL DEFAULT 0,
  `in_channel`           INTEGER NOT NULL DEFAULT 0,
  `last_discover_height` INTEGER NOT NULL DEFAULT 0
);

-- INVENTORY: persistent item storage.
-- slot values: bag, weapon, offhand, head, body, feet, ring, amulet
CREATE TABLE IF NOT EXISTS `inventory` (
  `rowid`     INTEGER PRIMARY KEY AUTOINCREMENT,
  `name`      TEXT NOT NULL,
  `item_id`   TEXT NOT NULL,
  `quantity`  INTEGER NOT NULL DEFAULT 1,
  `slot`      TEXT NOT NULL DEFAULT 'bag',
  `item_data` TEXT NULL,
  -- The duel visit holding this row in escrow, or NULL when it is free.
  -- An escrowed row still belongs to its owner and keeps its rowid, which
  -- is what lets a void hand back the EXACT object that was staked rather
  -- than one of equal value.  While set, the row cannot be equipped, used,
  -- unequipped into or discarded, and settlement reassigns `name` to the
  -- winner.  See docs/PVP_item_staking_checklist.md.
  `escrowed_visit` INTEGER NULL
);

CREATE INDEX IF NOT EXISTS `inventory_by_player`
    ON `inventory` (`name`);

CREATE INDEX IF NOT EXISTS `inventory_by_escrow`
    ON `inventory` (`escrowed_visit`);

-- KNOWN SPELLS: permanently unlocked spells.
CREATE TABLE IF NOT EXISTS `known_spells` (
  `name`     TEXT NOT NULL,
  `spell_id` TEXT NOT NULL,
  PRIMARY KEY (`name`, `spell_id`)
);

-- SEGMENTS: permanent map locations.  A segment persists forever once
-- discovered; its dungeon layout is derived deterministically from seed+depth.
--
-- A segment IS its world coordinate: (`world_x`, `world_y`) is the primary
-- key and the only identity a segment ever has.  There is deliberately no
-- surrogate id -- an allocated integer can be reused after a provisional
-- segment is pruned, which silently repoints every cached reference at a
-- different place.  The hub is (0, 0) and has no row.
CREATE TABLE IF NOT EXISTS `segments` (
  `world_x`        INTEGER NOT NULL,
  `world_y`        INTEGER NOT NULL,
  `discoverer`     TEXT NOT NULL,
  `seed`           TEXT NOT NULL,
  `depth`          INTEGER NOT NULL,
  -- Party size for co-op visits; Phase 1 of the multiplayer plan is
  -- 2-player co-op (SPEC_multiplayer_coop.md section 1).
  `max_players`    INTEGER NOT NULL DEFAULT 2,
  `created_height` INTEGER NOT NULL,
  `confirmed`      INTEGER NOT NULL DEFAULT 0,
  -- Direction of the gate aligned to the neighbour this segment was
  -- discovered from (NULL = unconstrained, e.g. discovered from the hub).
  -- Replay and the frontend regenerate the dungeon with this same gate
  -- constraint so the layout is byte-identical to discovery.
  `constraint_dir` TEXT NULL,
  PRIMARY KEY (`world_x`, `world_y`)
);

-- VISITS: temporary expeditions into segments.
-- Each visit has a lifecycle: open -> active -> completed/expired.
CREATE TABLE IF NOT EXISTS `visits` (
  `id`             INTEGER PRIMARY KEY NOT NULL,
  `segment_x`      INTEGER NOT NULL,
  `segment_y`      INTEGER NOT NULL,
  `initiator`      TEXT NOT NULL,
  `status`         TEXT NOT NULL DEFAULT 'open',
  `created_height` INTEGER NOT NULL,
  `started_height` INTEGER NULL,
  -- Hash of the block in which the visit went active.  With the id it is
  -- the visit's run salt (dungeongame.hpp RunSalt), which reseeds the
  -- monsters and floor loot so every visit is freshly populated.  NULL
  -- until active.
  `started_hash`   TEXT NULL,
  `settled_height` INTEGER NULL,
  -- Gate (by direction) the player entered this visit through; the replay
  -- and frontend spawn one tile inside it.  NULL = entered via `ec` with no
  -- direction, so spawn at the first room's centre.
  `entry_direction` TEXT NULL,
  -- 'coop' (the default, and every visit that predates duels) or 'duel'
  -- (SPEC_multiplayer_pvp.md section 1).  Hostility is a property of
  -- committed on-chain state, never of either player's claim.
  `mode`           TEXT NOT NULL DEFAULT 'coop',
  -- What the HOST of a duel antes up (0 = a friendly duel), the least a
  -- challenger may put up against it, and the escrowed total held by the
  -- visit.  Stakes need not match: a weaker player should be able to take a
  -- cheap shot at a strong one, so the host sets a floor rather than a
  -- price, and `min_stake` defaulting to `stake` reproduces matched stakes.
  -- The floor is what keeps the host from being freerolled: a duel
  -- activates as soon as it is full, so they never get to see who joined.
  -- The winner takes the pot at settlement; cancelling an open duel refunds
  -- it to the host, and a duel neither side can settle refunds every
  -- participant their own stake (spec section 12.5).
  `stake`          INTEGER NOT NULL DEFAULT 0,
  `min_stake`      INTEGER NOT NULL DEFAULT 0,
  `pot`            INTEGER NOT NULL DEFAULT 0,
  -- 1 for a fog duel (SPEC_psi_fog_duels.md section 2): a duel opened with
  -- `"fog": true` on `v`, in which each side sees the other only in sight.
  -- Fixed for the visit's life, so whether a run is fogged is committed
  -- on-chain state and never either player's claim.  0 for every co-op
  -- visit and every 4a duel.
  `fog`            INTEGER NOT NULL DEFAULT 0
);

CREATE INDEX IF NOT EXISTS `visits_by_status`
    ON `visits` (`status`);

CREATE INDEX IF NOT EXISTS `visits_by_segment`
    ON `visits` (`segment_x`, `segment_y`);

-- VISIT PARTICIPANTS
CREATE TABLE IF NOT EXISTS `visit_participants` (
  `visit_id`      INTEGER NOT NULL,
  `name`          TEXT NOT NULL,
  `joined_height` INTEGER NOT NULL,
  -- Gate (by direction, in the visited segment) this participant walked in
  -- through.  Co-op players enter from their own adjacent segments, so each
  -- has their own entry gate and spawns at it; NULL = the centre/ring spawn.
  `entry_direction` TEXT NULL,
  -- What THIS participant escrowed on entering a duel.  Refunds pay each
  -- participant their own amount back; 0 for every co-op participant.
  `stake`         INTEGER NOT NULL DEFAULT 0,
  -- Merged-log position at which this participant walked into the run
  -- (SPEC_multiplayer_coop.md section 12).  0 = present from the start,
  -- which is every host and every participant of a run that filled before
  -- it began.  A co-op join against a run already in progress inserts -1,
  -- pending, and the host's next settle-confirm resolves it to that
  -- confirm's length.  Canonical participant order is this column, then
  -- `name`, so a late joiner never renumbers anyone already in the log.
  `joined_at_action` INTEGER NOT NULL DEFAULT 0,
  -- What this participant's treasure chests derive from (SPEC_chests.md
  -- section 2): SHA-256 of the visit, the name, and the txid and block hash
  -- of the move that put them in the visit.  NULL = no chests: a duel, or a
  -- move below the network's chest activation height.
  `chest_anchor`  TEXT NULL,
  PRIMARY KEY (`visit_id`, `name`)
);

-- VISIT RESULTS: per-player outcomes from completed visits.
CREATE TABLE IF NOT EXISTS `visit_results` (
  `visit_id`    INTEGER NOT NULL,
  `name`        TEXT NOT NULL,
  `survived`      INTEGER NOT NULL DEFAULT 0,
  `xp_gained`     INTEGER NOT NULL DEFAULT 0,
  `gold_gained`   INTEGER NOT NULL DEFAULT 0,
  `kills`         INTEGER NOT NULL DEFAULT 0,
  `hp_remaining`  INTEGER NOT NULL DEFAULT 0,
  `exit_gate`     TEXT NULL,
  -- Duel outcome: 'won' or 'lost' (NULL for a co-op visit).  The winner is
  -- recomputed from the replay, so this records the verified result, not a
  -- claim (SPEC_multiplayer_pvp.md section 5).
  `duel`          TEXT NULL,
  PRIMARY KEY (`visit_id`, `name`)
);

-- LOOT CLAIMS: items awarded from completed visits.
CREATE TABLE IF NOT EXISTS `loot_claims` (
  `visit_id`  INTEGER NOT NULL,
  `name`      TEXT NOT NULL,
  `item_id`   TEXT NOT NULL,
  `quantity`  INTEGER NOT NULL DEFAULT 1
);

CREATE INDEX IF NOT EXISTS `loot_claims_by_visit`
    ON `loot_claims` (`visit_id`);

-- CHEST CLAIMS: treasure chests banked from completed visits
-- (SPEC_chests.md section 6).  Provenance only: the item itself is banked
-- through `loot_claims` and the inventory like any other find.
CREATE TABLE IF NOT EXISTS `chest_claims` (
  `visit_id`  INTEGER NOT NULL,
  `name`      TEXT NOT NULL,
  `idx`       INTEGER NOT NULL,
  `x`         INTEGER NOT NULL,
  `y`         INTEGER NOT NULL,
  `item_id`   TEXT NOT NULL,
  PRIMARY KEY (`visit_id`, `name`, `idx`)
);

-- SETTLE CONFIRMS: multiplayer settlement consent (SPEC_multiplayer_coop.md
-- section 7).  A participant's `sc` move records the hash of the merged
-- action log they agree to; the full `s` settle from another participant
-- executes only when every other participant has a matching confirm on
-- file.  Rows live only while the visit is active and are cleared on
-- settlement (or die with the visit on timeout/prune).
CREATE TABLE IF NOT EXISTS `settle_confirms` (
  `visit_id`  INTEGER NOT NULL,
  `name`      TEXT NOT NULL,
  `hash`      TEXT NOT NULL,
  -- Number of merged-log actions the hash covers (a checkpoint prefix, or
  -- the whole log at the end; SPEC_multiplayer_coop.md section 11).
  `len`       INTEGER NOT NULL DEFAULT 0,
  `height`    INTEGER NOT NULL,
  -- 1 for the confirm the GSP records on a late joiner's behalf when their
  -- join resolves (spec section 12): it lets the others abandon a joiner
  -- who never shows up, but it is not consent, so an ordinary settle may
  -- not rely on it.  Replaced by the joiner's own first `sc`.
  `implicit`  INTEGER NOT NULL DEFAULT 0,
  PRIMARY KEY (`visit_id`, `name`)
);

-- SEGMENT GATES: cached gate positions for each segment.
CREATE TABLE IF NOT EXISTS `segment_gates` (
  `segment_x`  INTEGER NOT NULL,
  `segment_y`  INTEGER NOT NULL,
  `direction`  TEXT NOT NULL,
  -- Tile position of the gate inside that segment's dungeon grid.
  `x`          INTEGER NOT NULL,
  `y`          INTEGER NOT NULL,
  PRIMARY KEY (`segment_x`, `segment_y`, `direction`)
);

-- SEGMENT LINKS: overworld graph connecting segments via gates.
-- Bidirectional: each connection has two rows.
CREATE TABLE IF NOT EXISTS `segment_links` (
  `from_x`         INTEGER NOT NULL,
  `from_y`         INTEGER NOT NULL,
  `from_direction` TEXT NOT NULL,
  `to_x`           INTEGER NOT NULL,
  `to_y`           INTEGER NOT NULL,
  `to_direction`   TEXT NOT NULL,
  PRIMARY KEY (`from_x`, `from_y`, `from_direction`)
);

CREATE INDEX IF NOT EXISTS `segment_links_to`
    ON `segment_links` (`to_x`, `to_y`, `to_direction`);
