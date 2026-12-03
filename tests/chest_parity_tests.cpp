/**
 * Public treasure chests (docs/SPEC_chests.md): the layout and loot
 * functions, the engine's visited record, and settlement paying a chest
 * out.  The PARITY-CHEST lines are pinned cross-language vectors: the
 * frontend's `npm test` (runChestVectors in src/game/parity_test.ts) must
 * print them byte for byte.
 */

#include "chests.hpp"
#include "dungeonai.hpp"
#include "dungeongame.hpp"
#include "hash.hpp"
#include "items.hpp"
#include "moveprocessor.hpp"
#include "statejson.hpp"
#include "testutils.hpp"

#include <gtest/gtest.h>

#include <cstdio>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace rog
{
namespace
{

/* The solo parity-equip fixture (as in travel_tests.cpp).  */
PlayerStats
FixtureStats ()
{
  PlayerStats stats;
  stats.level = 3;
  stats.strength = 12;
  stats.dexterity = 11;
  stats.constitution = 10;
  stats.intelligence = 10;
  return stats;
}

std::string
ParityAnchor (const int n)
{
  return Sha256Hex ("chest-parity-anchor-" + std::to_string (n));
}

std::string
LootLine ()
{
  std::ostringstream out;
  out << "PARITY-CHEST-LOOT";
  for (int depth = 1; depth <= 6; depth++)
    {
      out << " d" << depth << "=";
      for (int k = 0; k < 6; k++)
        {
          if (k > 0)
            out << ",";
          out << ChestLootMap (Sha256Hex ("chest-parity-loot-"
                                          + std::to_string (depth) + "-"
                                          + std::to_string (k)),
                               depth);
        }
    }
  return out.str ();
}

std::string
LayoutLine (const std::string& entryDir)
{
  const auto map = Dungeon::Generate ("parity-equip", 3);
  std::ostringstream out;
  out << "PARITY-CHEST-LAYOUT " << (entryDir.empty () ? "centre" : entryDir);
  for (int n = 0; n < 4; n++)
    {
      const auto chests = ChestLayout (map, ParityAnchor (n), entryDir, 3);
      out << " a" << n << "=" << chests.size () << ":";
      for (const auto& c : chests)
        out << "[" << c.x << "," << c.y << "," << c.itemId << "]";
    }
  return out.str ();
}

Action
Travel (const int dx, const int dy)
{
  Action a;
  a.type = Action::Type::Travel;
  a.dx = dx;
  a.dy = dy;
  return a;
}

Action
Move (const int dx, const int dy)
{
  Action a;
  a.type = Action::Type::Move;
  a.dx = dx;
  a.dy = dy;
  return a;
}

/* A scripted solo run on the fixture: travels and single moves, some of
   which are blocked (not applied, like a client that ignores them).  */
DungeonGame
VisitedRun ()
{
  auto game = DungeonGame::Create ("parity-equip", 3, FixtureStats (), 80,
                                   100, {}, {}, "south");
  const std::vector<Action> script = {
    Move (-1, -1), Travel (0, -1), Travel (0, -1), Move (1, 0),
    Move (0, -1), Travel (0, 1), Move (0, -1), Move (0, -1), Move (-1, -1),
    Travel (0, -1), Travel (1, -1), Move (0, 1),
  };
  for (const auto& a : script)
    game.ProcessAction (a);
  return game;
}

std::string
VisitedLine ()
{
  const auto game = VisitedRun ();
  std::string bitmap;
  int count = 0;
  for (int y = 0; y < Dungeon::HEIGHT; y++)
    for (int x = 0; x < Dungeon::WIDTH; x++)
      {
        const bool v = game.HasVisited (0, x, y);
        bitmap.push_back (v ? '1' : '0');
        count += v ? 1 : 0;
      }
  std::ostringstream out;
  out << "PARITY-CHEST-VISITED count=" << count << " at=" << game.GetPlayerX ()
      << "," << game.GetPlayerY () << " turns=" << game.GetTurnCount ()
      << " hash=" << Sha256Hex (bitmap);
  return out.str ();
}

/* ************************************************************************ */

TEST (ChestTests, Lemire)
{
  EXPECT_EQ (LemireReduce (0, 7), 0u);
  EXPECT_EQ (LemireReduce (0xffffffffu, 7), 6u);
  EXPECT_EQ (LemireReduce (0x80000000u, 10), 5u);
  EXPECT_EQ (HexU32 ("0000000aff"), 10u);
  EXPECT_EQ (HexU32 ("ffffffff"), 0xffffffffu);
}

TEST (ChestTests, LootComesFromTheTable)
{
  for (int depth = 1; depth <= 8; depth++)
    for (int k = 0; k < 200; k++)
      {
        const std::string id = ChestLootMap (
            Sha256Hex ("loot-" + std::to_string (k)), depth);
        const ItemDef* def = LookupItem (id);
        ASSERT_NE (def, nullptr) << id;
        if (id != "greater_health_potion")
          {
            EXPECT_LE (def->value, 50 + 25 * depth) << id;
            EXPECT_TRUE (def->type == "weapon" || def->type == "armor"
                           || def->type == "accessory") << id;
          }
      }
}

TEST (ChestTests, LayoutProperties)
{
  for (int n = 0; n < 40; n++)
    {
      const std::string seed = "chest-layout-" + std::to_string (n);
      const auto map = Dungeon::Generate (seed, 2);
      for (const std::string dir : {"", "north", "south", "east", "west"})
        {
          const auto chests = ChestLayout (map, ParityAnchor (n), dir, 2);
          ASSERT_LE (chests.size (), CHEST_MAX);
          std::set<std::pair<int, int>> tiles;
          const auto [ax, ay] = EntryPoint (map, dir);
          for (size_t k = 0; k < chests.size (); k++)
            {
              const auto& c = chests[k];
              EXPECT_EQ (c.index, static_cast<int> (k));
              EXPECT_EQ (map.GetTile (c.x, c.y), Tile::Floor);
              EXPECT_TRUE (tiles.insert ({c.x, c.y}).second);
              /* Walking distance is at least Chebyshev distance.  */
              EXPECT_GE (std::max (std::abs (c.x - ax), std::abs (c.y - ay)),
                         1);
              EXPECT_FALSE (c.itemId.empty ());
            }
          /* Same inputs, same chests.  */
          const auto again = ChestLayout (map, ParityAnchor (n), dir, 2);
          ASSERT_EQ (again.size (), chests.size ());
          for (size_t k = 0; k < chests.size (); k++)
            EXPECT_EQ (again[k].x, chests[k].x);
        }
    }
}

TEST (ChestTests, ParityLoot)
{
  const std::string line = LootLine ();
  std::printf ("%s\n", line.c_str ());
  EXPECT_EQ (line, "PARITY-CHEST-LOOT"
      " d1=short_sword,staff,scale_mail,iron_helmet,reinforced_boots,mace"
      " d2=amulet_of_health,mace,chainmail,long_sword,amulet_of_health,iron"
      "_sword"
      " d3=wooden_shield,iron_sword,tower_shield,ring_of_protection,iron_sh"
      "ield,greater_health_potion"
      " d4=scale_mail,leather_cap,iron_helmet,greater_health_potion,mace,pl"
      "ate_armor"
      " d5=mace,iron_helmet,studded_leather,tower_shield,bone_necklace,plat"
      "e_armor"
      " d6=scale_mail,wooden_shield,tower_shield,scale_mail,iron_boots,batt"
      "le_axe");
}

TEST (ChestTests, ParityLayout)
{
  for (const std::string dir : {"", "north", "south", "east", "west"})
    std::printf ("%s\n", LayoutLine (dir).c_str ());
  EXPECT_EQ (LayoutLine (""), "PARITY-CHEST-LAYOUT centre"
      " a0=2:[35,14,bone_necklace][38,17,bone_necklace]"
      " a1=1:[50,16,scale_mail]"
      " a2=2:[27,34,ring_of_protection][24,10,iron_shield]"
      " a3=1:[54,7,iron_helmet]");
  EXPECT_EQ (LayoutLine ("south"), "PARITY-CHEST-LAYOUT south"
      " a0=2:[63,14,bone_necklace][19,19,bone_necklace]"
      " a1=1:[41,17,scale_mail]"
      " a2=2:[60,34,ring_of_protection][28,11,iron_shield]"
      " a3=1:[42,8,iron_helmet]");
  EXPECT_EQ (LayoutLine ("west"), "PARITY-CHEST-LAYOUT west"
      " a0=2:[27,15,bone_necklace][65,21,bone_necklace]"
      " a1=1:[69,17,scale_mail]"
      " a2=2:[61,34,ring_of_protection][56,11,iron_shield]"
      " a3=1:[51,8,iron_helmet]");
}

TEST (ChestTests, ParityVisited)
{
  const std::string line = VisitedLine ();
  std::printf ("%s\n", line.c_str ());
  EXPECT_EQ (line, "PARITY-CHEST-VISITED count=22 at=14,17 turns=9"
      " hash=2ae12321a36d7564ff399aef24d0b2caa368da00f31c8cf23b4ba1a7803cf9"
      "30");
}

TEST (ChestTests, VisitedRecordsTravelAndPlacement)
{
  const auto game = VisitedRun ();
  /* The spawn tile counts.  */
  const auto fresh = DungeonGame::Create ("parity-equip", 3, FixtureStats (),
                                          80, 100, {}, {}, "south");
  EXPECT_TRUE (fresh.HasVisited (0, fresh.GetPlayerX (), fresh.GetPlayerY ()));
  EXPECT_TRUE (game.HasVisited (0, fresh.GetPlayerX (), fresh.GetPlayerY ()));
  EXPECT_TRUE (game.HasVisited (0, game.GetPlayerX (), game.GetPlayerY ()));

  /* A replay of the same log has the same record.  */
  const auto replay = DungeonGame::Replay ("parity-equip", 3, FixtureStats (),
                                           80, 100, {}, game.GetActionLog (),
                                           {}, "south");
  for (int y = 0; y < Dungeon::HEIGHT; y++)
    for (int x = 0; x < Dungeon::WIDTH; x++)
      ASSERT_EQ (replay.HasVisited (0, x, y), game.HasVisited (0, x, y));

  /* Out of range is never visited.  */
  EXPECT_FALSE (game.HasVisited (0, -1, 0));
  EXPECT_FALSE (game.HasVisited (5, 1, 1));
}

/* ************************************************************************ */

/* Settlement: a solo `ec` run that walks onto its chests and out through a
   gate banks their items; one that walks straight out banks none.  */
class ChestSettlementTests : public DBTest
{

protected:

  int64_t nextVisitId = 1;

  void
  ProcessMove (const std::string& name, const std::string& moveJson,
               const unsigned height, const std::string& txid = "tx",
               const Features& f = Features ())
  {
    Json::Value obj (Json::objectValue);
    obj["name"] = name;
    obj["txid"] = txid;
    obj["move"] = ParseJson (moveJson);
    Json::Value moves (Json::arrayValue);
    moves.append (obj);
    MoveProcessor proc (GetHandle (), height, nextVisitId,
                        "blk" + std::to_string (height), f);
    proc.ProcessAll (moves);
  }

  std::string
  Anchor (const int64_t visitId, const std::string& name)
  {
    sqlite3_stmt* stmt;
    sqlite3_prepare_v2 (GetHandle (),
      "SELECT `chest_anchor` FROM `visit_participants`"
      " WHERE `visit_id` = ?1 AND `name` = ?2",
      -1, &stmt, nullptr);
    sqlite3_bind_int64 (stmt, 1, visitId);
    sqlite3_bind_text (stmt, 2, name.c_str (), -1, SQLITE_TRANSIENT);
    std::string res;
    if (sqlite3_step (stmt) == SQLITE_ROW
          && sqlite3_column_type (stmt, 0) != SQLITE_NULL)
      res = reinterpret_cast<const char*> (sqlite3_column_text (stmt, 0));
    sqlite3_finalize (stmt);
    return res;
  }

  int64_t
  CountItem (const std::string& name, const std::string& itemId)
  {
    return QueryInt ("SELECT COALESCE(SUM(`quantity`), 0) FROM `inventory`"
                     " WHERE `name` = '" + name + "' AND `item_id` = '"
                     + itemId + "'");
  }

  /** Registers alice, discovers and confirms (1, 0), walks her onto it
      and enters its channel at height 400 (visit 1, centre entry).  */
  void
  Enter (const Features& f = Features ())
  {
    ProcessMove ("alice", R"({"r": {}})", 100);
    ProcessMove ("alice", R"({"d": {"depth": 2, "dir": "east"}})", 200, "s1");
    Execute ("UPDATE `segments` SET `confirmed` = 1"
             " WHERE `world_x` = 1 AND `world_y` = 0");
    ProcessMove ("alice", R"({"t": {"dir": "east"}})", 300, "tx1");
    /* Strong enough to fight through anything at depth 2.  */
    Execute ("UPDATE `players` SET `strength` = 40, `constitution` = 40,"
             " `hp` = 500, `max_hp` = 500 WHERE `name` = 'alice'");
    ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 400, "ectx", f);
  }

  int
  Depth ()
  {
    return QueryInt ("SELECT `depth` FROM `segments`"
                     " WHERE `world_x` = 1 AND `world_y` = 0");
  }

  std::string
  Seed ()
  {
    return QueryString ("SELECT `seed` FROM `segments`"
                        " WHERE `world_x` = 1 AND `world_y` = 0");
  }

  /** Plays visit 1 with PlayToGate through the waypoints and settles it
      with `xc` at height 500.  */
  DungeonGame
  PlayAndExit (const std::vector<std::pair<int, int>>& waypoints)
  {
    const auto stats = ComputePlayerStats (GetHandle (), "alice");
    const int hp = QueryInt ("SELECT `hp` FROM `players`"
                             " WHERE `name` = 'alice'");
    const int maxHp = QueryInt ("SELECT `max_hp` FROM `players`"
                                " WHERE `name` = 'alice'");
    DungeonGame::PotionList potions;
    for (const auto& [pid, q] : GetPlayerPotions (GetHandle (), "alice"))
      potions.push_back ({pid, q});

    auto game = PlayToGate (Seed (), Depth (), stats, hp, maxHp, potions, {}, "",
                            "", false, RunSalt (1, "blk400"), waypoints);

    Json::Value results (Json::objectValue);
    results["survived"] = game.HasSurvived ();
    results["xp"] = static_cast<Json::Int64> (game.GetTotalXp ());
    results["gold"] = static_cast<Json::Int64> (game.GetTotalGold ());
    results["kills"] = static_cast<Json::Int64> (game.GetTotalKills ());
    Json::Value xc (Json::objectValue);
    xc["id"] = 1;
    xc["results"] = results;
    xc["actions"] = ActionLogToJson (game.GetActionLog ());
    Json::Value mv (Json::objectValue);
    mv["xc"] = xc;
    Json::StreamWriterBuilder w;
    w["indentation"] = "";
    ProcessMove ("alice", Json::writeString (w, mv), 500);
    return game;
  }

};

TEST_F (ChestSettlementTests, AnchorFromTxidAndBlock)
{
  Enter ();
  EXPECT_EQ (Anchor (1, "alice"), ChestAnchor (1, "alice", "ectx", "blk400"));
}

TEST_F (ChestSettlementTests, NoAnchorWhenNeverOn)
{
  Features off;
  off.chestsHeight = -1;
  Enter (off);
  EXPECT_EQ (Anchor (1, "alice"), "");
}

TEST_F (ChestSettlementTests, NoAnchorBelowActivation)
{
  Features later;
  later.chestsHeight = 401;
  Enter (later);
  EXPECT_EQ (Anchor (1, "alice"), "");

  Features exact;
  exact.chestsHeight = 400;
  ProcessMove ("bob", R"({"r": {}})", 100);
  EXPECT_TRUE (exact.ChestsActive (400));
  EXPECT_FALSE (exact.ChestsActive (399));
}

TEST_F (ChestSettlementTests, ReachedChestsAreBanked)
{
  Enter ();
  const std::string anchor = Anchor (1, "alice");
  ASSERT_FALSE (anchor.empty ());

  const auto map = Dungeon::Generate (Seed (), Depth ());
  const auto chests = ChestLayout (map, anchor, "", Depth ());
  ASSERT_FALSE (chests.empty ());
  std::vector<std::pair<int, int>> waypoints;
  std::map<std::string, int64_t> before;
  for (const auto& c : chests)
    {
      waypoints.emplace_back (c.x, c.y);
      before[c.itemId] = CountItem ("alice", c.itemId);
    }

  const auto game = PlayAndExit (waypoints);
  ASSERT_TRUE (game.HasSurvived ());
  ASSERT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "completed");

  std::map<std::string, int64_t> expected;
  int reached = 0;
  for (const auto& c : chests)
    if (game.HasVisited (0, c.x, c.y))
      {
        ++reached;
        ++expected[c.itemId];
      }
  ASSERT_GT (reached, 0);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `chest_claims`"
                       " WHERE `name` = 'alice' AND `visit_id` = 1"),
             reached);

  /* Each reached chest's item is in the bag, on top of whatever the run
     picked up off the floor.  */
  std::map<std::string, int64_t> floor;
  for (const auto& l : game.GetLoot ())
    floor[l.itemId] += l.quantity;
  for (const auto& [id, n] : expected)
    EXPECT_EQ (CountItem ("alice", id), before[id] + n + floor[id]) << id;
  const auto visit = StateJsonExtractor (GetHandle ()).GetVisitInfo (1);
  EXPECT_EQ (static_cast<int> (visit["chests"]["alice"].size ()), reached);
}

TEST_F (ChestSettlementTests, WalkingStraightOutBanksNothing)
{
  Enter ();
  const auto game = PlayAndExit ({});
  ASSERT_TRUE (game.HasSurvived ());

  const auto map = Dungeon::Generate (Seed (), Depth ());
  int reached = 0;
  for (const auto& c : ChestLayout (map, Anchor (1, "alice"), "", Depth ()))
    reached += game.HasVisited (0, c.x, c.y) ? 1 : 0;
  EXPECT_EQ (reached, 0);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `chest_claims`"), 0);
}

TEST_F (ChestSettlementTests, CoopHostAndJoinerEachGetAnAnchor)
{
  ProcessMove ("alice", R"({"r": {}})", 100);
  ProcessMove ("bob", R"({"r": {}})", 100);
  ProcessMove ("alice", R"({"d": {"depth": 2, "dir": "east"}})", 200, "s1");
  Execute ("UPDATE `segments` SET `confirmed` = 1, `max_players` = 4"
           " WHERE `world_x` = 1 AND `world_y` = 0");

  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300, "vtx");
  /* A join in progress: the anchor is the `j` move's own.  */
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301, "jtx");
  EXPECT_EQ (Anchor (1, "alice"), ChestAnchor (1, "alice", "vtx", "blk300"));
  EXPECT_EQ (Anchor (1, "bob"), ChestAnchor (1, "bob", "jtx", "blk301"));
  EXPECT_EQ (QueryInt ("SELECT `joined_at_action` FROM `visit_participants`"
                       " WHERE `visit_id` = 1 AND `name` = 'bob'"), -1);
}

TEST_F (ChestSettlementTests, DuelsHaveNoChests)
{
  ProcessMove ("alice", R"({"r": {}})", 100);
  ProcessMove ("bob", R"({"r": {}})", 100);
  ProcessMove ("alice", R"({"d": {"depth": 2, "dir": "east"}})", 200, "s1");
  Execute ("UPDATE `segments` SET `confirmed` = 1"
           " WHERE `world_x` = 1 AND `world_y` = 0");

  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel"}})", 300);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);
  ASSERT_EQ (QueryInt ("SELECT COUNT(*) FROM `visit_participants`"
                       " WHERE `visit_id` = 1"), 2);
  EXPECT_EQ (Anchor (1, "alice"), "");
  EXPECT_EQ (Anchor (1, "bob"), "");
}

TEST_F (ChestSettlementTests, StateReportsFeaturesAndAnchors)
{
  Enter ();

  const auto state = StateJsonExtractor (GetHandle ()).FullState ();
  EXPECT_TRUE (state["features"]["chests"].asBool ());
  EXPECT_EQ (state["features"]["chests_height"].asInt64 (), 0);
  EXPECT_FALSE (state["features"]["vrf_loot"].asBool ());
  EXPECT_FALSE (state["features"]["sealed_trade"].asBool ());

  Features off;
  off.chestsHeight = -1;
  const auto offState = StateJsonExtractor (GetHandle (), off).FullState ();
  EXPECT_FALSE (offState["features"]["chests"].asBool ());
  EXPECT_TRUE (offState["features"]["chests_height"].isNull ());

  const StateJsonExtractor ext (GetHandle ());
  const auto info = ext.GetPlayerInfo ("alice");
  EXPECT_EQ (info["active_visit"]["chest_anchor"].asString (),
             Anchor (1, "alice"));
  const auto visit = ext.GetVisitInfo (1);
  EXPECT_EQ (visit["chest_anchors"]["alice"].asString (),
             Anchor (1, "alice"));
  EXPECT_FALSE (visit.isMember ("chests"));
}

} // anonymous namespace
} // namespace rog
