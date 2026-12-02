#include "statejson.hpp"

#include "rules.hpp"
#include "moveprocessor.hpp"
#include "testutils.hpp"

#include <glog/logging.h>
#include <gtest/gtest.h>

namespace rog
{
namespace
{

class StateJsonTests : public DBTest
{

protected:

  int64_t nextVisitId = 1;

  void ProcessMove (const std::string& name, const std::string& moveJson,
                    unsigned height = 100,
                    const std::string& txid = "deadbeef")
  {
    Json::Value obj (Json::objectValue);
    obj["name"] = name;
    obj["txid"] = txid;
    obj["move"] = ParseJson (moveJson);

    Json::Value moves (Json::arrayValue);
    moves.append (obj);

    MoveProcessor proc (GetHandle (), height, nextVisitId,
                        "blk" + std::to_string (height));
    proc.ProcessAll (moves);
  }

  StateJsonExtractor
  Extractor ()
  {
    return StateJsonExtractor (GetHandle ());
  }

};

// ============================================================
// GetPlayerInfo
// ============================================================

TEST_F (StateJsonTests, PlayerNotFound)
{
  auto info = Extractor ().GetPlayerInfo ("nobody");
  EXPECT_TRUE (info.isNull ());
}

TEST_F (StateJsonTests, BasicPlayerInfo)
{
  ProcessMove ("alice", R"({"r": {}})");

  auto info = Extractor ().GetPlayerInfo ("alice");
  ASSERT_FALSE (info.isNull ());

  EXPECT_EQ (info["name"].asString (), "alice");
  EXPECT_EQ (info["level"].asInt (), 1);
  EXPECT_EQ (info["xp"].asInt (), 0);
  EXPECT_EQ (info["gold"].asInt (), 0);

  EXPECT_EQ (info["stats"]["strength"].asInt (), 10);
  EXPECT_EQ (info["stats"]["dexterity"].asInt (), 10);
  EXPECT_EQ (info["stats"]["constitution"].asInt (), 10);
  EXPECT_EQ (info["stats"]["intelligence"].asInt (), 10);

  EXPECT_EQ (info["skill_points"].asInt (), 0);
  EXPECT_EQ (info["stat_points"].asInt (), 0);

  EXPECT_EQ (info["combat_record"]["kills"].asInt (), 0);
  EXPECT_EQ (info["combat_record"]["deaths"].asInt (), 0);
  EXPECT_EQ (info["combat_record"]["visits_completed"].asInt (), 0);

  EXPECT_EQ (info["hp"].asInt (), 100);
  EXPECT_EQ (info["max_hp"].asInt (), 100);
  EXPECT_EQ (info["segment"]["x"].asInt (), 0);
  EXPECT_EQ (info["segment"]["y"].asInt (), 0);
  EXPECT_EQ (info["in_channel"].asBool (), false);
  EXPECT_EQ (info["last_discover_height"].asInt (), 0);

  /* Effective stats from equipment (short_sword = 5 atk, leather_armor = 2 def).  */
  ASSERT_TRUE (info.isMember ("effective_stats"));
  EXPECT_EQ (info["effective_stats"]["equip_attack"].asInt (), 5);
  EXPECT_EQ (info["effective_stats"]["equip_defense"].asInt (), 2);
  EXPECT_GT (info["effective_stats"]["attack_power"].asInt (), 0);
  EXPECT_GT (info["effective_stats"]["defense"].asInt (), 0);
}

TEST_F (StateJsonTests, PlayerInventory)
{
  ProcessMove ("alice", R"({"r": {}})");

  auto info = Extractor ().GetPlayerInfo ("alice");
  const auto& inv = info["inventory"];

  ASSERT_EQ (inv.size (), 3u);

  /* Inventory is ordered by slot then item_id.  */
  bool hasWeapon = false, hasArmor = false, hasPotion = false;
  for (const auto& item : inv)
    {
      /* Each row should carry its SQLite rowid so the frontend can
         reference it in eq/uq moves.  */
      EXPECT_TRUE (item.isMember ("rowid"));
      EXPECT_GT (item["rowid"].asInt (), 0);

      if (item["item_id"].asString () == "short_sword")
        {
          EXPECT_EQ (item["slot"].asString (), "weapon");
          EXPECT_EQ (item["quantity"].asInt (), 1);
          hasWeapon = true;
        }
      else if (item["item_id"].asString () == "leather_armor")
        {
          EXPECT_EQ (item["slot"].asString (), "body");
          hasArmor = true;
        }
      else if (item["item_id"].asString () == "health_potion")
        {
          EXPECT_EQ (item["slot"].asString (), "bag");
          EXPECT_EQ (item["quantity"].asInt (), 3);
          hasPotion = true;
        }
    }
  EXPECT_TRUE (hasWeapon);
  EXPECT_TRUE (hasArmor);
  EXPECT_TRUE (hasPotion);
}

TEST_F (StateJsonTests, PlayerKnownSpells)
{
  ProcessMove ("alice", R"({"r": {}})");

  /* Manually insert a known spell.  */
  Execute ("INSERT INTO `known_spells` (`name`, `spell_id`)"
           " VALUES ('alice', 'magic_dart')");

  auto info = Extractor ().GetPlayerInfo ("alice");
  const auto& spells = info["known_spells"];

  ASSERT_EQ (spells.size (), 1u);
  EXPECT_EQ (spells[0].asString (), "magic_dart");
}

TEST_F (StateJsonTests, PlayerActiveVisit)
{
  ProcessMove ("alice", R"({"r": {}})");

  auto info = Extractor ().GetPlayerInfo ("alice");
  EXPECT_TRUE (info["active_visit"].isNull ());

  ProcessMove ("alice", R"({"d": {"depth": 2, "dir": "east"}})", 200);
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300);

  info = Extractor ().GetPlayerInfo ("alice");
  ASSERT_FALSE (info["active_visit"].isNull ());
  EXPECT_EQ (info["active_visit"]["visit_id"].asInt (), 1);
  EXPECT_EQ (info["active_visit"]["segment"]["x"].asInt (), 1);
  EXPECT_EQ (info["active_visit"]["segment"]["y"].asInt (), 0);
  EXPECT_EQ (info["active_visit"]["run_salt"].asString (), "1:blk300");
}

// ============================================================
// ListSegments
// ============================================================

TEST_F (StateJsonTests, ListSegmentsEmpty)
{
  auto segs = Extractor ().ListSegments ();
  EXPECT_EQ (segs.size (), 0u);
}

TEST_F (StateJsonTests, ListSegmentsAll)
{
  ProcessMove ("alice", R"({"r": {}})");
  ProcessMove ("bob", R"({"r": {}})");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  ProcessMove ("bob", R"({"d": {"depth": 3, "dir": "north"}})", 260, "s2");

  auto segs = Extractor ().ListSegments ();
  ASSERT_EQ (segs.size (), 2u);

  /* Listed in coordinate order: bob's (0, 1) before alice's (1, 0).  */
  EXPECT_EQ (segs[0]["x"].asInt (), 0);
  EXPECT_EQ (segs[0]["y"].asInt (), 1);
  EXPECT_EQ (segs[0]["discoverer"].asString (), "bob");
  EXPECT_EQ (segs[0]["depth"].asInt (), 1);
  EXPECT_EQ (segs[0]["visit_count"].asInt (), 0);

  EXPECT_EQ (segs[1]["x"].asInt (), 1);
  EXPECT_EQ (segs[1]["y"].asInt (), 0);
  EXPECT_EQ (segs[1]["discoverer"].asString (), "alice");
}

// ============================================================
// GetSegmentInfo
// ============================================================

TEST_F (StateJsonTests, SegmentNotFound)
{
  auto info = Extractor ().GetSegmentInfo (SegmentKey (99, 99));
  EXPECT_TRUE (info.isNull ());
}

TEST_F (StateJsonTests, SegmentInfoBasic)
{
  ProcessMove ("alice", R"({"r": {}})");
  ProcessMove ("alice", R"({"d": {"depth": 3, "dir": "east"}})", 200, "myseed");

  auto info = Extractor ().GetSegmentInfo (SegmentKey (1, 0));
  ASSERT_FALSE (info.isNull ());

  EXPECT_EQ (info["x"].asInt (), 1);
  EXPECT_EQ (info["y"].asInt (), 0);
  EXPECT_EQ (info["discoverer"].asString (), "alice");
  EXPECT_EQ (info["seed"].asString (), "myseed");
  EXPECT_EQ (info["depth"].asInt (), 1);  /* hub distance of (1, 0) */
  EXPECT_EQ (info["created_height"].asInt (), 200);

  /* Gates should be stored (4 directions).  */
  ASSERT_TRUE (info.isMember ("gates"));
  EXPECT_EQ (info["gates"].size (), 4u);
  EXPECT_TRUE (info["gates"].isMember ("north"));
  EXPECT_TRUE (info["gates"].isMember ("south"));
  EXPECT_TRUE (info["gates"].isMember ("east"));
  EXPECT_TRUE (info["gates"].isMember ("west"));

  /* Links and visits.  */
  EXPECT_TRUE (info.isMember ("links"));
  EXPECT_TRUE (info.isMember ("visits"));

  /* No auto-visit from discover.  */
  const auto& visits = info["visits"];
  EXPECT_EQ (visits.size (), 0u);
}

TEST_F (StateJsonTests, SegmentInfoWithLinks)
{
  ProcessMove ("alice", R"({"r": {}})");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");

  auto info = Extractor ().GetSegmentInfo (SegmentKey (1, 0));
  ASSERT_FALSE (info.isNull ());

  /* Should have a west link back to the hub.  */
  ASSERT_TRUE (info["links"].isMember ("west"));
  EXPECT_EQ (info["links"]["west"]["to"]["x"].asInt (), 0);
  EXPECT_EQ (info["links"]["west"]["to"]["y"].asInt (), 0);
  EXPECT_EQ (info["links"]["west"]["to_direction"].asString (), "east");
}

// ============================================================
// ListVisits
// ============================================================

TEST_F (StateJsonTests, ListVisitsEmpty)
{
  auto vis = Extractor ().ListVisits ("");
  EXPECT_EQ (vis.size (), 0u);
}

TEST_F (StateJsonTests, ListVisitsAll)
{
  ProcessMove ("alice", R"({"r": {}})");
  ProcessMove ("bob", R"({"r": {}})");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("bob", R"({"d": {"depth": 3, "dir": "north"}})", 260, "s2");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 0 AND `world_y` = 1");
  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300);
  ProcessMove ("bob", R"({"v": {"dir": "north"}})", 301);

  auto vis = Extractor ().ListVisits ("");
  ASSERT_EQ (vis.size (), 2u);

  EXPECT_EQ (vis[0]["id"].asInt (), 1);
  EXPECT_EQ (vis[0]["segment"]["x"].asInt (), 1);
  EXPECT_EQ (vis[0]["segment"]["y"].asInt (), 0);
  EXPECT_EQ (vis[0]["initiator"].asString (), "alice");
  EXPECT_EQ (vis[0]["status"].asString (), "active");
  EXPECT_EQ (vis[0]["players"].asInt (), 1);

  EXPECT_EQ (vis[1]["id"].asInt (), 2);
  EXPECT_EQ (vis[1]["segment"]["x"].asInt (), 0);
  EXPECT_EQ (vis[1]["segment"]["y"].asInt (), 1);
  EXPECT_EQ (vis[1]["initiator"].asString (), "bob");
}

TEST_F (StateJsonTests, ListVisitsFiltered)
{
  ProcessMove ("alice", R"({"r": {}})");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200);
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  /* Only a duel waits in a lobby; a co-op run is live at once.  */
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel"}})", 300);

  auto open = Extractor ().ListVisits ("open");
  EXPECT_EQ (open.size (), 1u);

  auto active = Extractor ().ListVisits ("active");
  EXPECT_EQ (active.size (), 0u);
}

// ============================================================
// GetVisitInfo
// ============================================================

TEST_F (StateJsonTests, VisitNotFound)
{
  auto info = Extractor ().GetVisitInfo (999);
  EXPECT_TRUE (info.isNull ());
}

TEST_F (StateJsonTests, VisitInfoBasic)
{
  ProcessMove ("alice", R"({"r": {}})");
  ProcessMove ("bob", R"({"r": {}})");
  ProcessMove ("alice", R"({"d": {"depth": 3, "dir": "east"}})", 200, "myseed");
  Execute ("UPDATE `segments` SET `confirmed` = 1, `max_players` = 4"
           " WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);

  auto info = Extractor ().GetVisitInfo (1);
  ASSERT_FALSE (info.isNull ());

  EXPECT_EQ (info["id"].asInt (), 1);
  EXPECT_EQ (info["segment"]["x"].asInt (), 1);
  EXPECT_EQ (info["segment"]["y"].asInt (), 0);
  EXPECT_EQ (info["initiator"].asString (), "alice");
  EXPECT_EQ (info["seed"].asString (), "myseed");
  EXPECT_EQ (info["depth"].asInt (), 1);  /* hub distance of (1, 0) */
  EXPECT_EQ (info["status"].asString (), "active");
  EXPECT_EQ (info["created_height"].asInt (), 300);
  EXPECT_EQ (info["run_salt"].asString (), "1:blk300");

  const auto& parts = info["participants"];
  ASSERT_EQ (parts.size (), 2u);
  EXPECT_EQ (parts[0].asString (), "alice");
  EXPECT_EQ (parts[1].asString (), "bob");

  /* Bob joined the run in progress and is pending until Alice's next
     checkpoint (coop spec section 12); a client needs this to know when,
     and at which action, he walks in.  */
  EXPECT_EQ (info["joined_at"]["alice"].asInt (), 0);
  EXPECT_EQ (info["joined_at"]["bob"].asInt (), -1);

  /* No results yet.  */
  EXPECT_FALSE (info.isMember ("results"));
}

TEST_F (StateJsonTests, VisitInfoConfirms)
{
  ProcessMove ("alice", R"({"r": {}})");
  ProcessMove ("bob", R"({"r": {}})");
  ProcessMove ("alice", R"({"d": {"depth": 3, "dir": "east"}})", 200, "myseed");
  Execute ("UPDATE `segments` SET `confirmed` = 1, `max_players` = 2"
           " WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel"}})", 300);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);

  /* Activating the visit records an opening confirm at length 0 for BOTH
     participants, so a player who never runs a client still sits inside
     the staleness machinery rather than freezing the other side until the
     void timeout.  */
  auto info = Extractor ().GetVisitInfo (1);
  ASSERT_TRUE (info["confirms"].isObject ());
  ASSERT_EQ (info["confirms"].size (), 2u);
  for (const auto& who : {"alice", "bob"})
    {
      ASSERT_TRUE (info["confirms"].isMember (who));
      EXPECT_EQ (info["confirms"][who]["n"].asInt (), 0);
      EXPECT_EQ (info["confirms"][who]["height"].asInt (), 301);
    }
  /* Both consent to the same empty log, so the hashes agree.  */
  EXPECT_EQ (info["confirms"]["alice"]["h"].asString (),
             info["confirms"]["bob"]["h"].asString ());

  const std::string hash (64, 'a');
  ProcessMove ("bob", R"({"sc": {"id": 1, "h": ")" + hash + R"(", "n": 12}})",
               400);

  info = Extractor ().GetVisitInfo (1);
  ASSERT_EQ (info["confirms"].size (), 2u);
  EXPECT_EQ (info["confirms"]["bob"]["h"].asString (), hash);
  EXPECT_EQ (info["confirms"]["bob"]["n"].asInt (), 12);
  EXPECT_EQ (info["confirms"]["bob"]["height"].asInt (), 400);
  /* alice never sent one of her own, so hers is still the opening confirm.  */
  EXPECT_EQ (info["confirms"]["alice"]["n"].asInt (), 0);
}

TEST_F (StateJsonTests, VisitInfoWithResults)
{
  ProcessMove ("alice", R"({"r": {}})");
  ProcessMove ("bob", R"({"r": {}})");
  ProcessMove ("charlie", R"({"r": {}})");
  ProcessMove ("dave", R"({"r": {}})");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);
  ProcessMove ("charlie", R"({"j": {"id": 1, "dir": "east"}})", 302);
  ProcessMove ("dave", R"({"j": {"id": 1, "dir": "east"}})", 303);

  /* Settle outcomes are written directly: this test exercises the state
     extractor, not the settlement protocol (which now requires a verified
     merged action log plus participant confirms; see the multiplayer
     settlement tests in moveprocessor_tests.cpp).  */
  Execute (
    "INSERT INTO `visit_results`"
    " (`visit_id`, `name`, `survived`, `xp_gained`, `gold_gained`, `kills`)"
    " VALUES (1, 'alice', 1, 100, 50, 5), (1, 'bob', 0, 20, 10, 1),"
    "        (1, 'charlie', 1, 0, 0, 0), (1, 'dave', 1, 0, 0, 0)");
  Execute (
    "INSERT INTO `loot_claims` (`visit_id`, `name`, `item_id`, `quantity`)"
    " VALUES (1, 'alice', 'iron_helmet', 1)");
  Execute (
    "UPDATE `visits` SET `status` = 'completed', `settled_height` = 300"
    " WHERE `id` = 1");

  auto info = Extractor ().GetVisitInfo (1);
  EXPECT_EQ (info["status"].asString (), "completed");
  EXPECT_EQ (info["settled_height"].asInt (), 300);

  ASSERT_TRUE (info.isMember ("results"));
  const auto& results = info["results"];
  ASSERT_EQ (results.size (), 4u);

  /* Results are ordered by name.  */
  EXPECT_EQ (results[0]["name"].asString (), "alice");
  EXPECT_EQ (results[0]["survived"].asBool (), true);
  EXPECT_EQ (results[0]["xp_gained"].asInt (), 100);
  EXPECT_EQ (results[0]["loot"].size (), 1u);
  EXPECT_EQ (results[0]["loot"][0]["item_id"].asString (), "iron_helmet");

  EXPECT_EQ (results[1]["name"].asString (), "bob");
  EXPECT_EQ (results[1]["survived"].asBool (), false);
}

// ============================================================
// FullState
// ============================================================

TEST_F (StateJsonTests, FullState)
{
  ProcessMove ("alice", R"({"r": {}})");
  ProcessMove ("bob", R"({"r": {}})");
  ProcessMove ("alice", R"({"d": {"depth": 2, "dir": "east"}})", 200);

  auto state = Extractor ().FullState ();

  EXPECT_EQ (state["players"].size (), 2u);
  EXPECT_EQ (state["players"][0]["name"].asString (), "alice");
  EXPECT_EQ (state["players"][1]["name"].asString (), "bob");

  /* Provisional segment (no auto-visit).  */
  EXPECT_EQ (state["segments"].size (), 1u);
  EXPECT_EQ (state["segments"][0]["discoverer"].asString (), "alice");

  /* No visits (discover doesn't create them).  */
  EXPECT_EQ (state["visits"].size (), 0u);
}

TEST_F (StateJsonTests, FullStateCarriesTheVersionHandshake)
{
  /* A client reads these before it lets anyone start a run: a rules
     mismatch means the run it plays locally would be rejected at
     settlement, which is a whole run lost to something catchable in the
     lobby (rules.hpp).  */
  auto state = Extractor ().FullState ();

  ASSERT_TRUE (state.isMember ("version"))
      << "clients cannot detect a rules mismatch without this";
  EXPECT_EQ (state["version"]["rules"].asInt (), RULES_VERSION);
  EXPECT_EQ (state["version"]["banking"].asInt (), BANKING_VERSION);

  /* Present on an empty world too: the handshake must not depend on there
     being any players or segments yet, or a fresh client cannot check it.  */
  EXPECT_GT (state["version"]["rules"].asInt (), 0);
  EXPECT_GT (state["version"]["banking"].asInt (), 0);
}

} // anonymous namespace
} // namespace rog
