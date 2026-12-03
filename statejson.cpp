#include "statejson.hpp"

#include "rules.hpp"
#include "combat.hpp"
#include "dungeongame.hpp"
#include "items.hpp"

#include <glog/logging.h>

namespace rog
{

namespace
{

/**
 * JSON for a reference to a segment.  A segment is named by its world
 * coordinate everywhere it appears, so every reference has this shape.
 */
/**
 * The items escrowed on a visit, as [{item_id, quantity, worth}].
 *
 * A challenger has to be able to see what is in the pot before deciding to
 * take a duel: a number alone cannot say "and a Long Sword", and the client
 * also needs the ROW COUNT to warn that winning would overflow the bag
 * before the GSP refuses the join for exactly that reason
 * (docs/PVP_item_staking_checklist.md items 10 to 12).
 *
 * Rowids are deliberately not exposed.  They are the owner's handle on
 * their own inventory and nothing outside it needs them; what a challenger
 * needs is what the thing is and what it is worth.
 */
Json::Value
StakedItems (sqlite3* db, const int64_t visitId)
{
  Json::Value out(Json::arrayValue);

  sqlite3_stmt* stmt;
  sqlite3_prepare_v2 (db,
    "SELECT `item_id`, `quantity` FROM `inventory`"
    " WHERE `escrowed_visit` = ?1 ORDER BY `rowid`",
    -1, &stmt, nullptr);
  sqlite3_bind_int64 (stmt, 1, visitId);
  while (sqlite3_step (stmt) == SQLITE_ROW)
    {
      const char* raw = reinterpret_cast<const char*> (
          sqlite3_column_text (stmt, 0));
      const std::string itemId = raw == nullptr ? "" : raw;
      const int64_t qty = sqlite3_column_int64 (stmt, 1);
      const ItemDef* def = LookupItem (itemId);

      Json::Value row(Json::objectValue);
      row["item_id"] = itemId;
      row["quantity"] = static_cast<Json::Int64> (qty);
      row["worth"] = static_cast<Json::Int64> (
          def == nullptr ? 0 : static_cast<int64_t> (def->value) * qty);
      out.append (row);
    }
  sqlite3_finalize (stmt);

  return out;
}

Json::Value
SegmentRef (const SegmentKey& seg)
{
  Json::Value res (Json::objectValue);
  res["x"] = seg.x;
  res["y"] = seg.y;
  return res;
}

/** Reads a segment reference out of two adjacent result columns.  */
SegmentKey
ReadSegmentKey (sqlite3_stmt* stmt, const int firstCol)
{
  return SegmentKey (
      static_cast<int> (sqlite3_column_int64 (stmt, firstCol)),
      static_cast<int> (sqlite3_column_int64 (stmt, firstCol + 1)));
}

} // anonymous namespace

Json::Value
StateJsonExtractor::GetPlayerInfo (const std::string& name) const
{
  /* Query player row.  */
  sqlite3_stmt* stmt;
  sqlite3_prepare_v2 (db,
    "SELECT `level`, `xp`, `gold`,"
    " `strength`, `dexterity`, `constitution`, `intelligence`,"
    " `skill_points`, `stat_points`,"
    " `kills`, `deaths`, `visits_completed`, `registered_height`,"
    " `hp`, `max_hp`, `current_x`, `current_y`, `in_channel`,"
    " `last_discover_height`"
    " FROM `players` WHERE `name` = ?1",
    -1, &stmt, nullptr);
  sqlite3_bind_text (stmt, 1, name.c_str (), -1, SQLITE_TRANSIENT);

  if (sqlite3_step (stmt) != SQLITE_ROW)
    {
      sqlite3_finalize (stmt);
      return Json::Value ();
    }

  Json::Value res (Json::objectValue);
  res["name"] = name;
  res["level"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 0));
  res["xp"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 1));
  res["gold"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 2));

  Json::Value stats (Json::objectValue);
  stats["strength"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 3));
  stats["dexterity"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 4));
  stats["constitution"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 5));
  stats["intelligence"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 6));
  res["stats"] = stats;

  res["skill_points"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 7));
  res["stat_points"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 8));

  Json::Value combat (Json::objectValue);
  combat["kills"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 9));
  combat["deaths"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 10));
  combat["visits_completed"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 11));
  res["combat_record"] = combat;

  res["registered_height"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 12));
  res["hp"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 13));
  res["max_hp"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 14));
  res["segment"] = SegmentRef (ReadSegmentKey (stmt, 15));
  res["in_channel"] = sqlite3_column_int64 (stmt, 17) != 0;
  res["last_discover_height"]
      = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 18));
  sqlite3_finalize (stmt);

  /* Effective combat stats (base + equipment).  The GSP replays a
     dungeon run with these effective stats (ComputePlayerStats), so the
     frontend and the proof generator must drive their live/solved runs
     with the same numbers — exposing them here keeps combat replay in
     sync once stat-granting gear (rings, amulets, shields) is equipped.  */
  const auto effectiveStats = ComputePlayerStats (db, name);
  Json::Value effective (Json::objectValue);
  effective["attack_power"] = PlayerAttackPower (effectiveStats);
  effective["defense"] = PlayerDefense (effectiveStats);
  effective["equip_attack"] = effectiveStats.equipAttack;
  effective["equip_defense"] = effectiveStats.equipDefense;
  effective["strength"] = effectiveStats.strength;
  effective["dexterity"] = effectiveStats.dexterity;
  effective["constitution"] = effectiveStats.constitution;
  effective["intelligence"] = effectiveStats.intelligence;
  res["effective_stats"] = effective;

  /* Query inventory.  Includes SQLite `rowid` so the frontend can
     reference specific inventory rows in `eq` / `uq` moves.  */
  Json::Value inventory (Json::arrayValue);
  sqlite3_prepare_v2 (db,
    "SELECT `rowid`, `item_id`, `quantity`, `slot`, `item_data`"
    " FROM `inventory` WHERE `name` = ?1"
    " ORDER BY `slot`, `item_id`",
    -1, &stmt, nullptr);
  sqlite3_bind_text (stmt, 1, name.c_str (), -1, SQLITE_TRANSIENT);

  while (sqlite3_step (stmt) == SQLITE_ROW)
    {
      Json::Value item (Json::objectValue);
      item["rowid"] = static_cast<Json::Int64> (
          sqlite3_column_int64 (stmt, 0));
      item["item_id"] = reinterpret_cast<const char*> (
          sqlite3_column_text (stmt, 1));
      item["quantity"] = static_cast<Json::Int64> (
          sqlite3_column_int64 (stmt, 2));
      item["slot"] = reinterpret_cast<const char*> (
          sqlite3_column_text (stmt, 3));
      if (sqlite3_column_type (stmt, 4) != SQLITE_NULL)
        item["item_data"] = reinterpret_cast<const char*> (
            sqlite3_column_text (stmt, 4));
      inventory.append (item);
    }
  sqlite3_finalize (stmt);
  res["inventory"] = inventory;

  /* Query known spells.  */
  Json::Value spells (Json::arrayValue);
  sqlite3_prepare_v2 (db,
    "SELECT `spell_id` FROM `known_spells`"
    " WHERE `name` = ?1 ORDER BY `spell_id`",
    -1, &stmt, nullptr);
  sqlite3_bind_text (stmt, 1, name.c_str (), -1, SQLITE_TRANSIENT);

  while (sqlite3_step (stmt) == SQLITE_ROW)
    {
      spells.append (reinterpret_cast<const char*> (
          sqlite3_column_text (stmt, 0)));
    }
  sqlite3_finalize (stmt);
  res["known_spells"] = spells;

  /* Check if player is currently in an active visit.  */
  sqlite3_prepare_v2 (db,
    "SELECT v.`id`, v.`segment_x`, v.`segment_y`, v.`entry_direction`,"
    " v.`started_hash`, vp.`chest_anchor`"
    " FROM `visit_participants` vp"
    " JOIN `visits` v ON vp.`visit_id` = v.`id`"
    " WHERE vp.`name` = ?1"
    " AND (v.`status` = 'open' OR v.`status` = 'active')"
    " LIMIT 1",
    -1, &stmt, nullptr);
  sqlite3_bind_text (stmt, 1, name.c_str (), -1, SQLITE_TRANSIENT);

  if (sqlite3_step (stmt) == SQLITE_ROW)
    {
      Json::Value av (Json::objectValue);
      av["visit_id"] = static_cast<Json::Int64> (
          sqlite3_column_int64 (stmt, 0));
      av["segment"] = SegmentRef (ReadSegmentKey (stmt, 1));
      const char* entryDir = reinterpret_cast<const char*> (
          sqlite3_column_text (stmt, 3));
      av["entry_direction"] = entryDir ? entryDir : "";
      /* What the client's engine must salt its run with (item 19).  */
      if (sqlite3_column_type (stmt, 4) != SQLITE_NULL)
        av["run_salt"] = RunSalt (
            sqlite3_column_int64 (stmt, 0),
            reinterpret_cast<const char*> (sqlite3_column_text (stmt, 4)));
      /* What this player's chests derive from (SPEC_chests.md).  */
      if (sqlite3_column_type (stmt, 5) != SQLITE_NULL)
        av["chest_anchor"] = reinterpret_cast<const char*> (
            sqlite3_column_text (stmt, 5));
      res["active_visit"] = av;
    }
  else
    res["active_visit"] = Json::Value ();
  sqlite3_finalize (stmt);

  return res;
}

Json::Value
StateJsonExtractor::ListSegments () const
{
  Json::Value result (Json::arrayValue);

  sqlite3_stmt* stmt;
  sqlite3_prepare_v2 (db,
    "SELECT `world_x`, `world_y`, `discoverer`, `depth`, `max_players`,"
    " `created_height`,"
    " (SELECT COUNT(*) FROM `visits` v"
    "  WHERE v.`segment_x` = s.`world_x` AND v.`segment_y` = s.`world_y`),"
    " `confirmed`"
    " FROM `segments` s ORDER BY `world_x`, `world_y`",
    -1, &stmt, nullptr);

  while (sqlite3_step (stmt) == SQLITE_ROW)
    {
      Json::Value seg (Json::objectValue);
      const SegmentKey key = ReadSegmentKey (stmt, 0);
      seg["x"] = key.x;
      seg["y"] = key.y;
      seg["discoverer"] = reinterpret_cast<const char*> (
          sqlite3_column_text (stmt, 2));
      seg["depth"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 3));
      seg["max_players"] = static_cast<Json::Int64> (
          sqlite3_column_int64 (stmt, 4));
      seg["created_height"] = static_cast<Json::Int64> (
          sqlite3_column_int64 (stmt, 5));
      seg["visit_count"] = static_cast<Json::Int64> (
          sqlite3_column_int64 (stmt, 6));
      seg["confirmed"] = sqlite3_column_int64 (stmt, 7) != 0;
      result.append (seg);
    }
  sqlite3_finalize (stmt);

  return result;
}

Json::Value
StateJsonExtractor::GetSegmentInfo (const SegmentKey& seg) const
{
  sqlite3_stmt* stmt;
  sqlite3_prepare_v2 (db,
    "SELECT `discoverer`, `seed`, `depth`, `max_players`, `created_height`,"
    " `confirmed`, `constraint_dir`"
    " FROM `segments` WHERE `world_x` = ?1 AND `world_y` = ?2",
    -1, &stmt, nullptr);
  sqlite3_bind_int64 (stmt, 1, seg.x);
  sqlite3_bind_int64 (stmt, 2, seg.y);

  if (sqlite3_step (stmt) != SQLITE_ROW)
    {
      sqlite3_finalize (stmt);
      return Json::Value ();
    }

  Json::Value res (Json::objectValue);
  res["x"] = seg.x;
  res["y"] = seg.y;
  res["discoverer"] = reinterpret_cast<const char*> (
      sqlite3_column_text (stmt, 0));
  res["seed"] = reinterpret_cast<const char*> (
      sqlite3_column_text (stmt, 1));
  res["depth"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 2));
  res["max_players"] = static_cast<Json::Int64> (
      sqlite3_column_int64 (stmt, 3));
  res["created_height"] = static_cast<Json::Int64> (
      sqlite3_column_int64 (stmt, 4));
  res["confirmed"] = sqlite3_column_int64 (stmt, 5) != 0;
  const char* constraintDir = reinterpret_cast<const char*> (
      sqlite3_column_text (stmt, 6));
  res["constraint_dir"] = constraintDir ? constraintDir : "";
  sqlite3_finalize (stmt);

  /* Gates for this segment.  */
  Json::Value gates (Json::objectValue);
  sqlite3_prepare_v2 (db,
    "SELECT `direction`, `x`, `y` FROM `segment_gates`"
    " WHERE `segment_x` = ?1 AND `segment_y` = ?2 ORDER BY `direction`",
    -1, &stmt, nullptr);
  sqlite3_bind_int64 (stmt, 1, seg.x);
  sqlite3_bind_int64 (stmt, 2, seg.y);

  while (sqlite3_step (stmt) == SQLITE_ROW)
    {
      Json::Value g (Json::objectValue);
      const std::string dir = reinterpret_cast<const char*> (
          sqlite3_column_text (stmt, 0));
      g["x"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 1));
      g["y"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 2));
      gates[dir] = g;
    }
  sqlite3_finalize (stmt);
  res["gates"] = gates;

  /* Links from this segment.  */
  Json::Value links (Json::objectValue);
  sqlite3_prepare_v2 (db,
    "SELECT `from_direction`, `to_x`, `to_y`, `to_direction`"
    " FROM `segment_links`"
    " WHERE `from_x` = ?1 AND `from_y` = ?2"
    " ORDER BY `from_direction`",
    -1, &stmt, nullptr);
  sqlite3_bind_int64 (stmt, 1, seg.x);
  sqlite3_bind_int64 (stmt, 2, seg.y);

  while (sqlite3_step (stmt) == SQLITE_ROW)
    {
      Json::Value lnk (Json::objectValue);
      const std::string dir = reinterpret_cast<const char*> (
          sqlite3_column_text (stmt, 0));
      lnk["to"] = SegmentRef (ReadSegmentKey (stmt, 1));
      lnk["to_direction"] = reinterpret_cast<const char*> (
          sqlite3_column_text (stmt, 3));
      links[dir] = lnk;
    }
  sqlite3_finalize (stmt);
  res["links"] = links;

  /* Visit history for this segment.  */
  Json::Value visits (Json::arrayValue);
  sqlite3_prepare_v2 (db,
    "SELECT `id`, `initiator`, `status`, `created_height`"
    " FROM `visits` WHERE `segment_x` = ?1 AND `segment_y` = ?2"
    " ORDER BY `id`",
    -1, &stmt, nullptr);
  sqlite3_bind_int64 (stmt, 1, seg.x);
  sqlite3_bind_int64 (stmt, 2, seg.y);

  while (sqlite3_step (stmt) == SQLITE_ROW)
    {
      Json::Value v (Json::objectValue);
      v["id"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 0));
      v["initiator"] = reinterpret_cast<const char*> (
          sqlite3_column_text (stmt, 1));
      v["status"] = reinterpret_cast<const char*> (
          sqlite3_column_text (stmt, 2));
      v["created_height"] = static_cast<Json::Int64> (
          sqlite3_column_int64 (stmt, 3));
      visits.append (v);
    }
  sqlite3_finalize (stmt);
  res["visits"] = visits;

  return res;
}

Json::Value
StateJsonExtractor::ListVisits (const std::string& status) const
{
  Json::Value result (Json::arrayValue);

  sqlite3_stmt* stmt;
  if (status.empty ())
    {
      sqlite3_prepare_v2 (db,
        "SELECT v.`id`, v.`segment_x`, v.`segment_y`, v.`initiator`,"
        " v.`status`, s.`depth`, s.`max_players`, v.`created_height`,"
        " (SELECT COUNT(*) FROM `visit_participants`"
        "  WHERE `visit_id` = v.`id`), v.`mode`, v.`stake`, v.`pot`,"
        " v.`min_stake`, v.`fog`"
        " FROM `visits` v"
        " JOIN `segments` s"
        "   ON v.`segment_x` = s.`world_x` AND v.`segment_y` = s.`world_y`"
        " ORDER BY v.`id`",
        -1, &stmt, nullptr);
    }
  else
    {
      sqlite3_prepare_v2 (db,
        "SELECT v.`id`, v.`segment_x`, v.`segment_y`, v.`initiator`,"
        " v.`status`, s.`depth`, s.`max_players`, v.`created_height`,"
        " (SELECT COUNT(*) FROM `visit_participants`"
        "  WHERE `visit_id` = v.`id`), v.`mode`, v.`stake`, v.`pot`,"
        " v.`min_stake`, v.`fog`"
        " FROM `visits` v"
        " JOIN `segments` s"
        "   ON v.`segment_x` = s.`world_x` AND v.`segment_y` = s.`world_y`"
        " WHERE v.`status` = ?1"
        " ORDER BY v.`id`",
        -1, &stmt, nullptr);
      sqlite3_bind_text (stmt, 1, status.c_str (), -1, SQLITE_TRANSIENT);
    }

  while (sqlite3_step (stmt) == SQLITE_ROW)
    {
      Json::Value vis (Json::objectValue);
      vis["id"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 0));
      vis["segment"] = SegmentRef (ReadSegmentKey (stmt, 1));
      vis["initiator"] = reinterpret_cast<const char*> (
          sqlite3_column_text (stmt, 3));
      vis["status"] = reinterpret_cast<const char*> (
          sqlite3_column_text (stmt, 4));
      vis["depth"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 5));
      vis["max_players"] = static_cast<Json::Int64> (
          sqlite3_column_int64 (stmt, 6));
      vis["created_height"] = static_cast<Json::Int64> (
          sqlite3_column_int64 (stmt, 7));
      vis["players"] = static_cast<Json::Int64> (
          sqlite3_column_int64 (stmt, 8));
      /* Duel lobby fields (SPEC_multiplayer_pvp.md section 9): the joiner
         sees the mode and the stake before deciding to join.  */
      vis["mode"] = reinterpret_cast<const char*> (
          sqlite3_column_text (stmt, 9));
      vis["stake"] = static_cast<Json::Int64> (
          sqlite3_column_int64 (stmt, 10));
      vis["min_stake"] = static_cast<Json::Int64> (
          sqlite3_column_int64 (stmt, 12));
      vis["pot"] = static_cast<Json::Int64> (
          sqlite3_column_int64 (stmt, 11));
      vis["staked_items"] = StakedItems (
          db, sqlite3_column_int64 (stmt, 0));
      /* A fogged duel (SPEC_psi_fog_duels.md section 2) is shown in the
         lobby too, so the joiner knows what kind of duel they enter.  */
      vis["fog"] = sqlite3_column_int64 (stmt, 13) != 0;
      result.append (vis);
    }
  sqlite3_finalize (stmt);

  return result;
}

Json::Value
StateJsonExtractor::GetVisitInfo (const int64_t visitId) const
{
  sqlite3_stmt* stmt;
  sqlite3_prepare_v2 (db,
    "SELECT v.`segment_x`, v.`segment_y`, v.`initiator`, v.`status`,"
    " v.`created_height`, v.`started_height`, v.`settled_height`,"
    " s.`depth`, s.`seed`, v.`mode`, v.`stake`, v.`pot`, v.`min_stake`,"
    " v.`fog`, v.`started_hash`"
    " FROM `visits` v"
    " JOIN `segments` s"
    "   ON v.`segment_x` = s.`world_x` AND v.`segment_y` = s.`world_y`"
    " WHERE v.`id` = ?1",
    -1, &stmt, nullptr);
  sqlite3_bind_int64 (stmt, 1, visitId);

  if (sqlite3_step (stmt) != SQLITE_ROW)
    {
      sqlite3_finalize (stmt);
      return Json::Value ();
    }

  Json::Value res (Json::objectValue);
  res["id"] = static_cast<Json::Int64> (visitId);
  res["segment"] = SegmentRef (ReadSegmentKey (stmt, 0));
  res["initiator"] = reinterpret_cast<const char*> (
      sqlite3_column_text (stmt, 2));
  res["status"] = reinterpret_cast<const char*> (
      sqlite3_column_text (stmt, 3));
  res["created_height"] = static_cast<Json::Int64> (
      sqlite3_column_int64 (stmt, 4));

  if (sqlite3_column_type (stmt, 5) != SQLITE_NULL)
    res["started_height"] = static_cast<Json::Int64> (
        sqlite3_column_int64 (stmt, 5));
  /* The run salt every client must build this visit's run with
     (ENGINE_BATCH item 19); present once the visit is active.  */
  if (sqlite3_column_type (stmt, 14) != SQLITE_NULL)
    res["run_salt"] = RunSalt (
        visitId,
        reinterpret_cast<const char*> (sqlite3_column_text (stmt, 14)));
  if (sqlite3_column_type (stmt, 6) != SQLITE_NULL)
    res["settled_height"] = static_cast<Json::Int64> (
        sqlite3_column_int64 (stmt, 6));

  /* Duel fields (SPEC_multiplayer_pvp.md section 9).  */
  res["mode"] = reinterpret_cast<const char*> (
      sqlite3_column_text (stmt, 9));
  res["stake"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 10));
  res["pot"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 11));
  res["min_stake"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 12));
  res["staked_items"] = StakedItems (db, visitId);
  res["fog"] = sqlite3_column_int64 (stmt, 13) != 0;

  res["depth"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 7));
  res["seed"] = reinterpret_cast<const char*> (
      sqlite3_column_text (stmt, 8));
  sqlite3_finalize (stmt);

  /* Participants.  */
  Json::Value participants (Json::arrayValue);
  Json::Value entryDirs (Json::objectValue);
  Json::Value joinedAt (Json::objectValue);
  Json::Value chestAnchors (Json::objectValue);
  sqlite3_prepare_v2 (db,
    "SELECT `name`, COALESCE(`entry_direction`, ''), `joined_at_action`,"
    " `chest_anchor`"
    " FROM `visit_participants`"
    " WHERE `visit_id` = ?1 ORDER BY `joined_height`, `name`",
    -1, &stmt, nullptr);
  sqlite3_bind_int64 (stmt, 1, visitId);

  while (sqlite3_step (stmt) == SQLITE_ROW)
    {
      const char* pName
          = reinterpret_cast<const char*> (sqlite3_column_text (stmt, 0));
      participants.append (pName);
      /* The gate each participant walks in through, so a client can build
         the same spawn the replay will (they enter from their own adjacent
         segments, so each has their own).  */
      entryDirs[pName]
          = reinterpret_cast<const char*> (sqlite3_column_text (stmt, 1));
      /* Where in the merged log each walked in (coop spec section 12): 0
         from the start, -1 joined a run in progress and still pending the
         host's next checkpoint.  Canonical order is this, then name, over
         everyone not pending.  */
      joinedAt[pName] = static_cast<Json::Int64> (
          sqlite3_column_int64 (stmt, 2));
      /* Each participant's chest anchor (SPEC_chests.md section 2), for
         those who have one: a client draws everyone's chests from it.  */
      if (sqlite3_column_type (stmt, 3) != SQLITE_NULL)
        chestAnchors[pName] = reinterpret_cast<const char*> (
            sqlite3_column_text (stmt, 3));
    }
  sqlite3_finalize (stmt);
  res["participants"] = participants;
  res["entry_directions"] = entryDirs;
  res["joined_at"] = joinedAt;
  res["chest_anchors"] = chestAnchors;

  /* Chests banked at settlement (SPEC_chests.md section 6).  */
  Json::Value chests (Json::objectValue);
  sqlite3_prepare_v2 (db,
    "SELECT `name`, `idx`, `x`, `y`, `item_id` FROM `chest_claims`"
    " WHERE `visit_id` = ?1 ORDER BY `name`, `idx`",
    -1, &stmt, nullptr);
  sqlite3_bind_int64 (stmt, 1, visitId);
  while (sqlite3_step (stmt) == SQLITE_ROW)
    {
      const std::string pName
          = reinterpret_cast<const char*> (sqlite3_column_text (stmt, 0));
      Json::Value c (Json::objectValue);
      c["i"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 1));
      c["x"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 2));
      c["y"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 3));
      c["item"] = reinterpret_cast<const char*> (
          sqlite3_column_text (stmt, 4));
      if (!chests.isMember (pName))
        chests[pName] = Json::Value (Json::arrayValue);
      chests[pName].append (c);
    }
  sqlite3_finalize (stmt);
  if (!chests.empty ())
    res["chests"] = chests;

  /* Settlement confirms on file (spec section 7): name -> log hash.  The
     settling client polls this to learn when every other participant's
     `sc` has landed before it submits `s`.  Cleared on settlement.  */
  Json::Value confirms (Json::objectValue);
  sqlite3_prepare_v2 (db,
    "SELECT `name`, `hash`, `len`, `height` FROM `settle_confirms`"
    " WHERE `visit_id` = ?1 ORDER BY `name`",
    -1, &stmt, nullptr);
  sqlite3_bind_int64 (stmt, 1, visitId);
  while (sqlite3_step (stmt) == SQLITE_ROW)
    {
      Json::Value c (Json::objectValue);
      c["h"] = reinterpret_cast<const char*> (sqlite3_column_text (stmt, 1));
      c["n"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 2));
      c["height"] = static_cast<Json::Int64> (
          sqlite3_column_int64 (stmt, 3));
      confirms[reinterpret_cast<const char*> (
          sqlite3_column_text (stmt, 0))] = c;
    }
  sqlite3_finalize (stmt);
  res["confirms"] = confirms;

  /* Results (if settled).  */
  Json::Value results (Json::arrayValue);
  sqlite3_prepare_v2 (db,
    "SELECT `name`, `survived`, `xp_gained`, `gold_gained`, `kills`"
    " FROM `visit_results` WHERE `visit_id` = ?1"
    " ORDER BY `name`",
    -1, &stmt, nullptr);
  sqlite3_bind_int64 (stmt, 1, visitId);

  while (sqlite3_step (stmt) == SQLITE_ROW)
    {
      const std::string pName = reinterpret_cast<const char*> (
          sqlite3_column_text (stmt, 0));

      Json::Value r (Json::objectValue);
      r["name"] = pName;
      r["survived"] = sqlite3_column_int64 (stmt, 1) != 0;
      r["xp_gained"] = static_cast<Json::Int64> (
          sqlite3_column_int64 (stmt, 2));
      r["gold_gained"] = static_cast<Json::Int64> (
          sqlite3_column_int64 (stmt, 3));
      r["kills"] = static_cast<Json::Int64> (
          sqlite3_column_int64 (stmt, 4));

      /* Loot for this player in this visit.  */
      Json::Value loot (Json::arrayValue);
      sqlite3_stmt* lStmt;
      sqlite3_prepare_v2 (db,
        "SELECT `item_id`, `quantity` FROM `loot_claims`"
        " WHERE `visit_id` = ?1 AND `name` = ?2",
        -1, &lStmt, nullptr);
      sqlite3_bind_int64 (lStmt, 1, visitId);
      sqlite3_bind_text (lStmt, 2, pName.c_str (), -1, SQLITE_TRANSIENT);

      while (sqlite3_step (lStmt) == SQLITE_ROW)
        {
          Json::Value l (Json::objectValue);
          l["item_id"] = reinterpret_cast<const char*> (
              sqlite3_column_text (lStmt, 0));
          l["quantity"] = static_cast<Json::Int64> (
              sqlite3_column_int64 (lStmt, 1));
          loot.append (l);
        }
      sqlite3_finalize (lStmt);
      r["loot"] = loot;

      results.append (r);
    }
  sqlite3_finalize (stmt);

  if (!results.empty ())
    res["results"] = results;

  return res;
}

Json::Value
StateJsonExtractor::FullState () const
{
  Json::Value res (Json::objectValue);

  /* Version handshake (rules.hpp).  A client compares these BEFORE it lets
     anyone start a run: a rules mismatch means the run it plays locally
     would be rejected at settlement, which is a whole run wasted for a
     failure that is free to catch here.  */
  Json::Value rules (Json::objectValue);
  rules["rules"] = RULES_VERSION;
  rules["banking"] = BANKING_VERSION;
  res["version"] = rules;

  /* Per-network feature switches (SPEC_chests.md section 7), so a client
     offers only what this network has.  */
  Json::Value feat (Json::objectValue);
  feat["chests"] = features.chestsHeight >= 0;
  feat["chests_height"] = features.chestsHeight >= 0
      ? Json::Value (static_cast<Json::Int64> (features.chestsHeight))
      : Json::Value ();
  feat["vrf_loot"] = false;
  feat["sealed_trade"] = false;
  res["features"] = feat;

  /* All players (summary).  */
  Json::Value players (Json::arrayValue);
  sqlite3_stmt* stmt;
  sqlite3_prepare_v2 (db,
    "SELECT `name`, `level`, `gold`, `kills`, `deaths`, `visits_completed`,"
    " `hp`, `max_hp`, `current_x`, `current_y`, `in_channel`"
    " FROM `players` ORDER BY `name`",
    -1, &stmt, nullptr);

  while (sqlite3_step (stmt) == SQLITE_ROW)
    {
      Json::Value p (Json::objectValue);
      p["name"] = reinterpret_cast<const char*> (
          sqlite3_column_text (stmt, 0));
      p["level"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 1));
      p["gold"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 2));
      p["kills"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 3));
      p["deaths"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 4));
      p["visits_completed"] = static_cast<Json::Int64> (
          sqlite3_column_int64 (stmt, 5));
      p["hp"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 6));
      p["max_hp"] = static_cast<Json::Int64> (sqlite3_column_int64 (stmt, 7));
      p["segment"] = SegmentRef (ReadSegmentKey (stmt, 8));
      p["in_channel"] = sqlite3_column_int64 (stmt, 10) != 0;
      players.append (p);
    }
  sqlite3_finalize (stmt);
  res["players"] = players;

  /* All permanent segments.  */
  res["segments"] = ListSegments ();

  /* Open and active visits.  */
  res["visits"] = ListVisits ("");

  /* Dungeon ID (world instance identifier).  */
  sqlite3_prepare_v2 (db,
    "SELECT `value` FROM `meta` WHERE `key` = 'dungeon_id'",
    -1, &stmt, nullptr);
  if (sqlite3_step (stmt) == SQLITE_ROW)
    res["dungeon_id"] = reinterpret_cast<const char*> (
        sqlite3_column_text (stmt, 0));
  sqlite3_finalize (stmt);

  return res;
}

} // namespace rog
