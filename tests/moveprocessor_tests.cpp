#include "moveprocessor.hpp"
#include "testutils.hpp"

#include "dungeonai.hpp"
#include "dungeongame.hpp"
#include "hash.hpp"
#include "items.hpp"

#include <glog/logging.h>
#include <gtest/gtest.h>

#include <json/json.h>

#include <climits>
#include <cmath>
#include <cstdlib>
#include <map>
#include <queue>
#include <string>
#include <utility>
#include <vector>

namespace rog
{
namespace
{

/* BfsStepToward, PlayToGate, and ActionLogToJson now live in
   dungeonai.{hpp,cpp} so the standalone roguelike-play binary can
   generate the same winning proofs these tests rely on.  */

class MoveProcessorTests : public DBTest
{

protected:

  int64_t nextVisitId = 1;

  /**
   * Processes a single move at the given block height.
   */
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

  /**
   * Registers a player at the given height (convenience helper).
   */
  void RegisterPlayer (const std::string& name, unsigned height = 100)
  {
    ProcessMove (name, R"({"r": {}})", height);
  }

};

// ============================================================
// Player registration tests
// ============================================================

TEST_F (MoveProcessorTests, RegisterValid)
{
  RegisterPlayer ("alice");

  EXPECT_EQ (QueryInt (
    "SELECT `level` FROM `players` WHERE `name` = 'alice'"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT `xp` FROM `players` WHERE `name` = 'alice'"), 0);
  EXPECT_EQ (QueryInt (
    "SELECT `gold` FROM `players` WHERE `name` = 'alice'"), 0);
  EXPECT_EQ (QueryInt (
    "SELECT `strength` FROM `players` WHERE `name` = 'alice'"), 10);
  EXPECT_EQ (QueryInt (
    "SELECT `dexterity` FROM `players` WHERE `name` = 'alice'"), 10);
  EXPECT_EQ (QueryInt (
    "SELECT `constitution` FROM `players` WHERE `name` = 'alice'"), 10);
  EXPECT_EQ (QueryInt (
    "SELECT `intelligence` FROM `players` WHERE `name` = 'alice'"), 10);
  EXPECT_EQ (QueryInt (
    "SELECT `registered_height` FROM `players` WHERE `name` = 'alice'"), 100);

  /* HP initialized from constitution: 50 + 10*5 = 100.  */
  EXPECT_EQ (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"), 100);
  EXPECT_EQ (QueryInt (
    "SELECT `max_hp` FROM `players` WHERE `name` = 'alice'"), 100);
  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (0, 0));
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 0);
}

TEST_F (MoveProcessorTests, RegisterNameRule)
{
  /* What is allowed: ASCII letters, digits, '_', '-', '.', up to
     MAX_PLAYER_NAME_BYTES bytes.  */
  const std::vector<std::string> good = {
    "a", "alice", "Alice", "bot_7", "m1700000000_3", "ui-abc123", "a.b",
    std::string (MAX_PLAYER_NAME_BYTES, 'x'),
  };
  for (const auto& n : good)
    {
      EXPECT_TRUE (IsValidPlayerName (n)) << n;
      RegisterPlayer (n);
    }
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `players`"),
             static_cast<int> (good.size ()));

  /* What is not: markup, quotes, spaces, control characters, anything
     outside ASCII (look-alikes, zero-width and direction marks included),
     the empty name, and one byte too long.  */
  const std::vector<std::string> bad = {
    "",
    std::string (MAX_PLAYER_NAME_BYTES + 1, 'x'),
    "<img src=x onerror=alert(1)>",
    "a<b", "a>b", "a&b", "a\"b", "a'b", "a`b", "a b", " alice", "alice ",
    "a/b", "a\\b", "a=b", "a;b", "a:b", "a,b", "a@b", "a#b", "a%b",
    "a\tb", "a\nb", std::string ("a\0b", 3), "a\x7f" "b",
    "al\xd1\x96" "ce",          /* Cyrillic i in place of the Latin one */
    "alice\xe2\x80\x8b",        /* zero-width space */
    "\xe2\x80\xae" "ecila",     /* right-to-left override */
    "\xc3\xa9",                 /* e acute */
    "\xff",                     /* not UTF-8 at all */
  };
  for (const auto& n : bad)
    {
      EXPECT_FALSE (IsValidPlayerName (n)) << n;
      RegisterPlayer (n);
    }
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `players`"),
             static_cast<int> (good.size ()));
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `inventory`"),
             3 * static_cast<int> (good.size ()));
}

TEST_F (MoveProcessorTests, RegisterStartingItems)
{
  RegisterPlayer ("alice");

  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `inventory` WHERE `name` = 'alice'"), 3);

  EXPECT_EQ (QueryString (
    "SELECT `slot` FROM `inventory`"
    " WHERE `name` = 'alice' AND `item_id` = 'short_sword'"), "weapon");

  EXPECT_EQ (QueryString (
    "SELECT `slot` FROM `inventory`"
    " WHERE `name` = 'alice' AND `item_id` = 'leather_armor'"), "body");

  EXPECT_EQ (QueryInt (
    "SELECT `quantity` FROM `inventory`"
    " WHERE `name` = 'alice' AND `item_id` = 'health_potion'"), 3);

  EXPECT_EQ (QueryString (
    "SELECT `slot` FROM `inventory`"
    " WHERE `name` = 'alice' AND `item_id` = 'health_potion'"), "bag");
}

TEST_F (MoveProcessorTests, RegisterDuplicate)
{
  RegisterPlayer ("alice");
  RegisterPlayer ("alice", 200);

  /* Still only one player row.  */
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `players` WHERE `name` = 'alice'"), 1);

  /* Height is still from the first registration.  */
  EXPECT_EQ (QueryInt (
    "SELECT `registered_height` FROM `players` WHERE `name` = 'alice'"), 100);
}

TEST_F (MoveProcessorTests, RegisterMultiplePlayers)
{
  RegisterPlayer ("alice", 100);
  RegisterPlayer ("bob", 101);
  RegisterPlayer ("charlie", 102);

  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `players`"), 3);

  /* Each player gets their own starting items.  */
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `inventory`"), 9);
}

TEST_F (MoveProcessorTests, RegisterInvalidMoveFormat)
{
  /* Non-empty register object should be rejected.  */
  ProcessMove ("alice", R"({"r": {"extra": 1}})");
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `players`"), 0);

  /* Non-object register value.  */
  ProcessMove ("alice", R"({"r": 42})");
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `players`"), 0);
}

TEST_F (MoveProcessorTests, RegisterIgnoresMultipleActions)
{
  /* Move with multiple action keys should be rejected.  */
  ProcessMove ("alice", R"({"r": {}, "d": {"depth": 1}})");
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `players`"), 0);
}

// ============================================================
// Segment discovery tests
// ============================================================

TEST_F (MoveProcessorTests, DiscoverValid)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 3, "dir": "east"}})", 200, "abc123");

  /* Provisional segment created (confirmed=0).  */
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments`"), 1);
  EXPECT_EQ (QueryString (
    "SELECT `discoverer` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"), "alice");
  EXPECT_EQ (QueryInt (
    "SELECT `depth` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT `confirmed` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"), 0);

  /* No visit auto-created (player must enter channel separately).  */
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 0);

  /* Discovery cooldown recorded.  */
  EXPECT_EQ (QueryInt (
    "SELECT `last_discover_height` FROM `players` WHERE `name` = 'alice'"), 200);
}

TEST_F (MoveProcessorTests, DiscoverUnregistered)
{
  ProcessMove ("nobody", R"({"d": {"depth": 2, "dir": "east"}})");
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments`"), 0);
}

TEST_F (MoveProcessorTests, DiscoverDepthOutOfRange)
{
  RegisterPlayer ("alice");

  ProcessMove ("alice", R"({"d": {"depth": 0}})");
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments`"), 0);

  ProcessMove ("alice", R"({"d": {"depth": 21}})");
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments`"), 0);
}

TEST_F (MoveProcessorTests, DiscoverCooldown)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200);

  /* Second discover should fail — cooldown (50 blocks).  */
  ProcessMove ("alice", R"({"d": {"depth": 2, "dir": "north"}})", 210);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments`"), 1);

  /* After cooldown, it should succeed (different direction).  */
  ProcessMove ("alice", R"({"d": {"depth": 2, "dir": "north"}})", 251, "seed2");
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments`"), 2);
}

TEST_F (MoveProcessorTests, FirstDiscoverHasNoCooldown)
{
  /* A player who has never discovered (last_discover_height = 0) must be
     able to discover immediately, even at a very low chain height — the
     cooldown only applies between discoveries, not to the first one.  */
  RegisterPlayer ("alice", 2);
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 5, "seed1");
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments`"), 1);
}

// ============================================================
// Revisit tests (new "v" move)
// ============================================================

TEST_F (MoveProcessorTests, VisitExistingSegment)
{
  RegisterPlayer ("alice");

  /* Discover and confirm a segment.  */
  ProcessMove ("alice", R"({"d": {"depth": 2, "dir": "east"}})", 200, "seed1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  /* Revisit the confirmed segment.  */
  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 400);

  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 1);
  EXPECT_EQ (QueryString (
    "SELECT `initiator` FROM `visits` WHERE `id` = 1"), "alice");

  /* Hosting no longer waits (coop spec section 12): the run is live from
     the host's first step, with the host present from action 0.  */
  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");
  /* The block it went active in is half of its run salt (item 19).  */
  EXPECT_EQ (QueryString (
    "SELECT `started_hash` FROM `visits` WHERE `id` = 1"), "blk400");
  EXPECT_EQ (QueryInt (
    "SELECT `started_height` FROM `visits` WHERE `id` = 1"), 400);
  EXPECT_EQ (QueryInt (
    "SELECT `joined_at_action` FROM `visit_participants`"
    " WHERE `visit_id` = 1 AND `name` = 'alice'"), 0);
}

TEST_F (MoveProcessorTests, CannotVisitNonexistentSegment)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"v": {"dir": "west"}})", 200);

  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 0);
}

TEST_F (MoveProcessorTests, CannotHostTwoVisitsAtOnce)
{
  RegisterPlayer ("alice");

  /* Discover and confirm a segment.  */
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200);
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 1);

  /* Alice is already waiting in her own open visit.  */
  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 301);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 1);
}

TEST_F (MoveProcessorTests, TwoPartiesCanRunOneSegment)
{
  /* Runs are instances: a segment holding one party (or one soloist) is
     not closed to another.  The old one-visit-per-segment rule is gone.  */
  RegisterPlayer ("alice");
  RegisterPlayer ("bob");

  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200);
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300);
  ProcessMove ("bob", R"({"v": {"dir": "east"}})", 301);

  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 2);
  EXPECT_EQ (QueryString (
    "SELECT `initiator` FROM `visits` WHERE `id` = 2"), "bob");
}

TEST_F (MoveProcessorTests, CannotHostWithoutAGateThatWay)
{
  /* You walk into a co-op run through one of your own gates, so there has
     to be a segment on the other side of it.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200);
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  /* Nothing north of the hub.  */
  ProcessMove ("alice", R"({"v": {"dir": "north"}})", 300);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 0);
}

TEST_F (MoveProcessorTests, CannotHostOnProvisionalSegment)
{
  /* The frontier stays solo: a provisional segment must be confirmed by a
     completed solo run before a party can meet there (spec section 8).  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200);

  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 0);
}

TEST_F (MoveProcessorTests, HostFromARunNeedsASettlement)
{
  /* Hosting is a gate-walk that waits, so from inside a run it must carry
     the settlement for that run: otherwise the run would be abandoned.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 300, "tx1");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 400);
  ASSERT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);
  const int64_t before = QueryInt ("SELECT COUNT(*) FROM `visits`");

  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 401);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), before);
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);
}

TEST_F (MoveProcessorTests, HostOutOfARunTakesNoSettlement)
{
  /* At the hub there is nothing to settle, so a settlement body is a
     malformed move rather than a free reward.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  ProcessMove ("alice", R"({"v": {"dir": "east", "settlement": {"results": {
    "survived": true, "xp": 0, "gold": 0, "kills": 0
  }, "actions": ""}}})", 300);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 0);
}

TEST_F (MoveProcessorTests, JoinMustBeAdjacentToTheVisit)
{
  /* Bob stands at the hub; visit 1 is on (1, 0).  Walking north from the
     hub leads to (0, 1), not to the visit, so the join is refused.  */
  RegisterPlayer ("alice");
  RegisterPlayer ("bob");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  Execute ("UPDATE `segments` SET `confirmed` = 1, `max_players` = 4"
           " WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300);

  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "north"}})", 301);
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_participants` WHERE `visit_id` = 1"), 1);

  /* Walking east does lead there.  */
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 302);
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_participants` WHERE `visit_id` = 1"), 2);
}

TEST_F (MoveProcessorTests, VisitRecordsEachParticipantsEntryGate)
{
  RegisterPlayer ("alice");
  RegisterPlayer ("bob");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  /* Both walk east out of the hub, so both come in through (1, 0)'s west
     gate; the engine's ring scan keeps them off the same tile.  */
  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);

  EXPECT_EQ (QueryString (
    "SELECT `entry_direction` FROM `visit_participants`"
    " WHERE `visit_id` = 1 AND `name` = 'alice'"), "west");
  EXPECT_EQ (QueryString (
    "SELECT `entry_direction` FROM `visit_participants`"
    " WHERE `visit_id` = 1 AND `name` = 'bob'"), "west");
  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");
}

TEST_F (MoveProcessorTests, CannotVisitNonexistentSegment_v2)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"v": {"dir": "west"}})", 200);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 0);
}

// ============================================================
// Visit join tests
// ============================================================

TEST_F (MoveProcessorTests, JoinValid)
{
  RegisterPlayer ("alice");
  RegisterPlayer ("bob");
  ProcessMove ("alice", R"({"d": {"depth": 2, "dir": "east"}})", 200);
  /* Larger party than the 2-player default, so the visit stays open.  */
  Execute ("UPDATE `segments` SET `confirmed` = 1, `max_players` = 4"
           " WHERE `world_x` = 1 AND `world_y` = 0");

  /* Alice starts a visit.  */
  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300);

  /* Bob joins.  */
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);

  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_participants` WHERE `visit_id` = 1"), 2);

  /* The run was already going; Bob is pending until Alice's next
     checkpoint says where in her log he walks in.  */
  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");
  EXPECT_EQ (QueryInt (
    "SELECT `joined_at_action` FROM `visit_participants`"
    " WHERE `visit_id` = 1 AND `name` = 'bob'"), -1);
}

TEST_F (MoveProcessorTests, JoinsInProgressFillSeatsWithoutRestarting)
{
  RegisterPlayer ("alice");
  RegisterPlayer ("bob");
  RegisterPlayer ("charlie");
  RegisterPlayer ("dave");

  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200);
  Execute ("UPDATE `segments` SET `confirmed` = 1, `max_players` = 4"
           " WHERE `world_x` = 1 AND `world_y` = 0");

  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);
  ProcessMove ("charlie", R"({"j": {"id": 1, "dir": "east"}})", 302);
  ProcessMove ("dave", R"({"j": {"id": 1, "dir": "east"}})", 303);

  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_participants` WHERE `visit_id` = 1"), 4);

  /* Filling the last seat changes nothing: the run started with Alice.  */
  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");
  EXPECT_EQ (QueryInt (
    "SELECT `started_height` FROM `visits` WHERE `id` = 1"), 300);
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_participants`"
    " WHERE `visit_id` = 1 AND `joined_at_action` = -1"), 3);

  /* A fifth player finds it full.  */
  RegisterPlayer ("erin");
  ProcessMove ("erin", R"({"j": {"id": 1, "dir": "east"}})", 304);
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_participants` WHERE `visit_id` = 1"), 4);
}

TEST_F (MoveProcessorTests, JoinNonexistentVisit)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"j": {"id": 999, "dir": "east"}})");

  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visit_participants`"), 0);
}

TEST_F (MoveProcessorTests, JoinAlreadyInVisit)
{
  RegisterPlayer ("alice");
  RegisterPlayer ("bob");
  RegisterPlayer ("charlie");

  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200);
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300);

  /* Bob joins visit 1.  */
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);

  /* Charlie creates another segment + visit.  */
  ProcessMove ("charlie", R"({"d": {"depth": 2, "dir": "north"}})", 260, "s2");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 0 AND `world_y` = 1");
  ProcessMove ("charlie", R"({"v": {"dir": "north"}})", 310);

  /* Bob tries to join visit 2 — blocked, already in visit 1.  */
  ProcessMove ("bob", R"({"j": {"id": 2, "dir": "north"}})", 311);
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_participants` WHERE `visit_id` = 2"), 1);
}

// ============================================================
// Visit leave tests
// ============================================================

TEST_F (MoveProcessorTests, LeaveValid)
{
  RegisterPlayer ("alice");
  RegisterPlayer ("bob");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200);
  /* Bob joins Alice's run in progress and walks away again before her
     next checkpoint places him.  */
  Execute ("UPDATE `segments` SET `confirmed` = 1, `max_players` = 4"
           " WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);

  ProcessMove ("bob", R"({"lv": {"id": 1}})", 302);

  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_participants` WHERE `visit_id` = 1"), 1);
}

TEST_F (MoveProcessorTests, LeaveByInitiatorCancelsOpenVisit)
{
  /* Only a duel still has a lobby (coop spec section 12), so it is the
     only visit a host can cancel.  */
  RegisterPlayer ("alice");
  RegisterPlayer ("bob");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200);
  Execute ("UPDATE `segments` SET `confirmed` = 1"
           " WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel"}})", 300);
  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "open");

  /* The host leaving cancels the visit and releases everyone.  */
  ProcessMove ("alice", R"({"lv": {"id": 1}})", 302);

  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_participants` WHERE `visit_id` = 1"), 0);
  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "cancelled");

  /* The segment is free again: bob can host on it right away.  */
  ProcessMove ("bob", R"({"v": {"dir": "east"}})", 303);
  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 2"), "active");
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_participants` WHERE `visit_id` = 2"), 1);
}

TEST_F (MoveProcessorTests, LeaveByInitiatorCannotCancelActiveVisit)
{
  RegisterPlayer ("alice");
  RegisterPlayer ("bob");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200);
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);  /* activates (2-player) */

  ProcessMove ("alice", R"({"lv": {"id": 1}})", 302);

  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_participants` WHERE `visit_id` = 1"), 2);
}

TEST_F (MoveProcessorTests, StatAndInventoryMovesBlockedDuringVisit)
{
  RegisterPlayer ("alice");
  RegisterPlayer ("bob");
  Execute ("UPDATE `players` SET `stat_points` = 1 WHERE `name` = 'alice'");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200);
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  /* Baseline: out of any visit the moves work.  */
  const int64_t potionRow = QueryInt (
    "SELECT `rowid` FROM `inventory` WHERE `name` = 'alice'"
    " AND `item_id` = 'health_potion'");
  ProcessMove ("alice", R"({"ui": {"item": "health_potion"}})", 250);
  EXPECT_EQ (QueryInt (
    "SELECT `quantity` FROM `inventory` WHERE `rowid` = "
    + std::to_string (potionRow)), 2);

  /* Parked in an OPEN co-op visit: the replay will run with the on-chain
     stats/inventory at settle time, so none of these may change them.  */
  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300);

  ProcessMove ("alice", R"({"as": {"stat": "strength"}})", 301);
  EXPECT_EQ (QueryInt (
    "SELECT `stat_points` FROM `players` WHERE `name` = 'alice'"), 1);

  ProcessMove ("alice", R"({"ui": {"item": "health_potion"}})", 302);
  EXPECT_EQ (QueryInt (
    "SELECT `quantity` FROM `inventory` WHERE `rowid` = "
    + std::to_string (potionRow)), 2);

  const int64_t swordRow = QueryInt (
    "SELECT `rowid` FROM `inventory` WHERE `name` = 'alice'"
    " AND `item_id` = 'short_sword'");
  ProcessMove ("alice", R"({"uq": {"rowid": )" + std::to_string (swordRow)
               + "}}", 303);
  EXPECT_EQ (QueryString (
    "SELECT `slot` FROM `inventory` WHERE `rowid` = "
    + std::to_string (swordRow)), "weapon");

  ProcessMove ("alice", R"({"di": {"rowid": )" + std::to_string (potionRow)
               + "}}", 304);
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `inventory` WHERE `rowid` = "
    + std::to_string (potionRow)), 1);
}

TEST_F (MoveProcessorTests, LeaveNotInVisit)
{
  RegisterPlayer ("alice");
  RegisterPlayer ("bob");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200);
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300);

  /* Bob never joined.  */
  ProcessMove ("bob", R"({"lv": {"id": 1}})", 301);

  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_participants` WHERE `visit_id` = 1"), 1);
}

TEST_F (MoveProcessorTests, JoinAfterLeave)
{
  RegisterPlayer ("alice");
  RegisterPlayer ("bob");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200);
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);
  ProcessMove ("bob", R"({"lv": {"id": 1}})", 302);

  /* Bob can rejoin after leaving.  */
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 303);

  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_participants` WHERE `visit_id` = 1"), 2);
}

// ============================================================
// Pool split (SPEC_multiplayer_coop.md section 5a)
// ============================================================

TEST (SplitPoolTests, ProRataExact)
{
  EXPECT_EQ (SplitPool (100, {50, 50}), (std::vector<int64_t>{50, 50}));
  EXPECT_EQ (SplitPool (100, {75, 25}), (std::vector<int64_t>{75, 25}));
}

TEST (SplitPoolTests, SingleDamageDealerTakesAll)
{
  EXPECT_EQ (SplitPool (100, {40, 0}), (std::vector<int64_t>{100, 0}));
  EXPECT_EQ (SplitPool (7, {0, 3}), (std::vector<int64_t>{0, 7}));
}

TEST (SplitPoolTests, RemainderToLargestFraction)
{
  /* floors are {3, 6}; the leftover unit goes to index 1 (remainder 2/3
     beats 1/3).  */
  EXPECT_EQ (SplitPool (10, {1, 2}), (std::vector<int64_t>{3, 7}));
}

TEST (SplitPoolTests, RemainderTieGoesToLowerIndex)
{
  /* floors are {1, 1}; equal remainders, so index 0 gets the leftover.  */
  EXPECT_EQ (SplitPool (3, {1, 1}), (std::vector<int64_t>{2, 1}));
}

TEST (SplitPoolTests, ZeroDamageAndZeroPool)
{
  EXPECT_EQ (SplitPool (100, {0, 0}), (std::vector<int64_t>{0, 0}));
  EXPECT_EQ (SplitPool (0, {5, 3}), (std::vector<int64_t>{0, 0}));
}

TEST (SplitPoolTests, ConservesPool)
{
  const auto shares = SplitPool (101, {7, 11, 3});
  int64_t sum = 0;
  for (const auto s : shares)
    sum += s;
  EXPECT_EQ (sum, 101);
}

// ============================================================
// Multiplayer settlement tests (SPEC_multiplayer_coop.md sections 6-8)
// ============================================================

class CoopSettleTests : public MoveProcessorTests
{

protected:

  void SetUp () override
  {
    RegisterPlayer ("alice");
    RegisterPlayer ("bob");
    ProcessMove ("alice", R"({"d": {"depth": 3, "dir": "east"}})",
                 200, "seed123");
    Execute ("UPDATE `segments` SET `confirmed` = 1, `max_players` = 2"
             " WHERE `world_x` = 1 AND `world_y` = 0");
    ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300);
    ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);

    /* The run is live from Alice's `v`; Bob's join waits for her next
       checkpoint (coop spec section 12).  Her client checkpoints the moment
       it sees the join, before she has acted, so he walks in at action 0:
       present from the start, which is what every test below assumes.  */
    ProcessMove ("alice", R"({"sc": {"id": 1, "h": ")"
                 + SettleLogHash (1, {}) + R"(", "n": 0}})", 302);
  }

  /**
   * Rebuilds the co-op engine game exactly as the GSP settlement replay
   * will: same seed, depth, constraints, and per-participant setups in
   * canonical (name) order.
   */
  DungeonGame BuildCoopGame ()
  {
    sqlite3* dbh = GetHandle ();
    const std::string seed = QueryString (
      "SELECT `seed` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0");
    const int depth = QueryInt (
      "SELECT `depth` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0");

    std::vector<Gate> constraints;
    const std::string cdir = QueryString (
      "SELECT COALESCE(`constraint_dir`, '') FROM `segments`"
      " WHERE `world_x` = 1 AND `world_y` = 0");
    if (!cdir.empty ())
      {
        Gate g;
        g.direction = cdir;
        g.x = QueryInt (
          "SELECT `x` FROM `segment_gates` WHERE `segment_x` = 1"
          " AND `segment_y` = 0 AND `direction` = '" + cdir + "'");
        g.y = QueryInt (
          "SELECT `y` FROM `segment_gates` WHERE `segment_x` = 1"
          " AND `segment_y` = 0 AND `direction` = '" + cdir + "'");
        constraints.push_back (g);
      }

    std::vector<DungeonGame::PlayerSetup> setups;
    for (const std::string p : {"alice", "bob"})
      {
        DungeonGame::PlayerSetup s;
        /* Both walked east out of the hub in SetUp, so both come in
           through the segment's west gate (the engine's ring scan keeps
           them off the same tile).  The GSP's replay reads these from
           `visit_participants`; this mirrors it.  */
        s.entryDir = QueryString (
          "SELECT `entry_direction` FROM `visit_participants`"
          " WHERE `visit_id` = 1 AND `name` = '" + p + "'");
        s.stats = ComputePlayerStats (dbh, p);
        s.hp = QueryInt (
          "SELECT `hp` FROM `players` WHERE `name` = '" + p + "'");
        s.maxHp = QueryInt (
          "SELECT `max_hp` FROM `players` WHERE `name` = '" + p + "'");
        for (const auto& [pid, pqty] : GetPlayerPotions (dbh, p))
          s.potions.push_back ({pid, pqty});

        sqlite3_stmt* stmt;
        sqlite3_prepare_v2 (dbh,
          "SELECT `rowid`, `item_id`, `slot` FROM `inventory`"
          " WHERE `name` = ?1 ORDER BY `rowid`",
          -1, &stmt, nullptr);
        sqlite3_bind_text (stmt, 1, p.c_str (), -1, SQLITE_TRANSIENT);
        while (sqlite3_step (stmt) == SQLITE_ROW)
          {
            EntryInventoryItem item;
            item.rowid = sqlite3_column_int64 (stmt, 0);
            item.itemId = reinterpret_cast<const char*> (
                sqlite3_column_text (stmt, 1));
            item.slot = reinterpret_cast<const char*> (
                sqlite3_column_text (stmt, 2));
            s.inventory.push_back (item);
          }
        sqlite3_finalize (stmt);

        setups.push_back (s);
      }
    /* The visit's run salt, read back exactly as the GSP does.  */
    return DungeonGame::CreateMulti (seed, depth, setups, constraints,
                                     RunSalt (1, QueryString (
        "SELECT IFNULL(`started_hash`, '') FROM `visits` WHERE `id` = 1")));
  }

  /** `rounds` full rounds of waits by both participants.  */
  static std::vector<LoggedAction> WaitRounds (const int rounds)
  {
    std::vector<LoggedAction> log;
    Action wait;
    wait.type = Action::Type::Wait;
    for (int r = 0; r < rounds; r++)
      {
        log.push_back ({0, wait});
        log.push_back ({1, wait});
      }
    return log;
  }

  /**
   * Canonical consent hash of a merged log.  Independent re-implementation
   * of the processor's encoding (spec section 7), so this test also locks
   * the wire format: if the implementation drifts, these tests fail.
   */
  static std::string LogHash (const int64_t visitId,
                              const std::vector<LoggedAction>& log)
  {
    std::string data = "rog-settle-v1\n" + std::to_string (visitId) + "\n";
    for (const auto& la : log)
      {
        data += std::to_string (la.actor);
        switch (la.action.type)
          {
          case Action::Type::Move:
            data += " move " + std::to_string (la.action.dx)
                  + " " + std::to_string (la.action.dy);
            break;
          case Action::Type::Pickup:
            data += " pickup";
            break;
          case Action::Type::UseItem:
            data += " use " + la.action.itemId;
            break;
          case Action::Type::EnterGate:
            data += " gate";
            break;
          case Action::Type::Wait:
            data += " wait";
            break;
          case Action::Type::Equip:
            data += " equip " + std::to_string (la.action.rowid)
                  + " " + la.action.slot;
            break;
          case Action::Type::Unequip:
            data += " unequip " + std::to_string (la.action.rowid);
            break;
          case Action::Type::Commit:
            data += " commit " + la.action.hex;
            break;
          case Action::Type::Reveal:
            data += " reveal " + la.action.hex;
            break;
          case Action::Type::Travel:
            data += " travel " + std::to_string (la.action.dx)
                  + " " + std::to_string (la.action.dy);
            break;
          }
        data += "\n";
      }
    return Sha256Hex (data);
  }

  /** Wire JSON for a merged log (wait-only logs are all these tests need).  */
  static std::string MergedLogJson (const std::vector<LoggedAction>& log)
  {
    std::string out = "[";
    for (size_t k = 0; k < log.size (); k++)
      {
        if (k > 0)
          out += ",";
        out += R"({"i": )" + std::to_string (log[k].actor)
             + R"(, "type": "wait"})";
      }
    return out + "]";
  }

  /** Claims for a wait-only run: nobody exits, nothing gained.  */
  static std::string ZeroClaims ()
  {
    return R"([
      {"p": "alice", "survived": false, "xp": 0, "gold": 0, "kills": 0},
      {"p": "bob", "survived": false, "xp": 0, "gold": 0, "kills": 0}])";
  }

  void Confirm (const std::string& name, const std::string& hash,
                const int64_t n = 6, unsigned height = 400)
  {
    ProcessMove (name,
                 R"({"sc": {"id": 1, "h": ")" + hash
                 + R"(", "n": )" + std::to_string (n) + "}}", height);
  }

  void Settle (const std::string& name, const std::string& claims,
               const std::string& actions, unsigned height = 401,
               const int64_t soloFrom = -1)
  {
    const std::string solo = soloFrom < 0 ? ""
        : R"(, "solo_from": )" + std::to_string (soloFrom);
    ProcessMove (name,
                 R"({"s": {"id": 1, "results": )" + claims
                 + R"(, "actions": )" + actions + solo + "}}", height);
  }

  /**
   * Alice (participant 0) walks to the nearest gate and exits, alone: a
   * BFS step at a time over the static map, attacking anything in the
   * way.  Returns the actions taken (all by participant 0).
   */
  static std::vector<LoggedAction> WalkToGate (DungeonGame& game)
  {
    std::vector<LoggedAction> out;
    const auto& d = game.GetDungeon ();
    for (int step = 0; step < 600 && !game.IsGameOver ()
                       && game.IsPlayerActive (0); step++)
      {
        const int px = game.GetPlayerX (0), py = game.GetPlayerY (0);
        if (d.GetTile (px, py) == Tile::Gate)
          {
            Action g;
            g.type = Action::Type::EnterGate;
            EXPECT_TRUE (game.ProcessAction (0, g));
            out.push_back ({0, g});
            break;
          }
        /* BFS to the nearest gate tile.  */
        std::vector<int> prev (Dungeon::WIDTH * Dungeon::HEIGHT, -1);
        std::queue<int> q;
        const int start = py * Dungeon::WIDTH + px;
        prev[start] = start;
        q.push (start);
        int goal = -1;
        while (!q.empty () && goal < 0)
          {
            const int cur = q.front ();
            q.pop ();
            const int cx = cur % Dungeon::WIDTH, cy = cur / Dungeon::WIDTH;
            if (d.GetTile (cx, cy) == Tile::Gate && cur != start)
              {
                goal = cur;
                break;
              }
            for (int dy = -1; dy <= 1; dy++)
              for (int dx = -1; dx <= 1; dx++)
                {
                  if (dx == 0 && dy == 0)
                    continue;
                  const int nx = cx + dx, ny = cy + dy;
                  if (nx < 0 || nx >= Dungeon::WIDTH
                      || ny < 0 || ny >= Dungeon::HEIGHT)
                    continue;
                  if (d.GetTile (nx, ny) == Tile::Wall)
                    continue;
                  const int k = ny * Dungeon::WIDTH + nx;
                  if (prev[k] != -1)
                    continue;
                  prev[k] = cur;
                  q.push (k);
                }
          }
        if (goal < 0)
          break;
        int cur = goal;
        while (prev[cur] != start)
          cur = prev[cur];
        Action mv;
        mv.type = Action::Type::Move;
        mv.dx = cur % Dungeon::WIDTH - px;
        mv.dy = cur / Dungeon::WIDTH - py;
        if (!game.ProcessAction (0, mv))
          {
            Action w;
            w.type = Action::Type::Wait;
            EXPECT_TRUE (game.ProcessAction (0, w));
            out.push_back ({0, w});
          }
        else
          out.push_back ({0, mv});
      }
    return out;
  }

  /** Wire JSON for a merged log with real actions.  */
  static std::string FullLogJson (const std::vector<LoggedAction>& log)
  {
    Json::Value arr (Json::arrayValue);
    for (const auto& la : log)
      {
        Json::Value a (Json::objectValue);
        a["i"] = la.actor;
        switch (la.action.type)
          {
          case Action::Type::Move:
            a["type"] = "move";
            a["dx"] = la.action.dx;
            a["dy"] = la.action.dy;
            break;
          case Action::Type::Pickup: a["type"] = "pickup"; break;
          case Action::Type::UseItem:
            a["type"] = "use";
            a["item"] = la.action.itemId;
            break;
          case Action::Type::EnterGate: a["type"] = "gate"; break;
          case Action::Type::Wait: a["type"] = "wait"; break;
          case Action::Type::Equip:
            a["type"] = "equip";
            a["rowid"] = static_cast<Json::Int64> (la.action.rowid);
            a["slot"] = la.action.slot;
            break;
          case Action::Type::Unequip:
            a["type"] = "unequip";
            a["rowid"] = static_cast<Json::Int64> (la.action.rowid);
            break;
          case Action::Type::Commit:
            a["type"] = "commit";
            a["h"] = la.action.hex;
            break;
          case Action::Type::Reveal:
            a["type"] = "reveal";
            a["s"] = la.action.hex;
            break;
          case Action::Type::Travel:
            a["type"] = "travel";
            a["dx"] = la.action.dx;
            a["dy"] = la.action.dy;
            break;
          }
        arr.append (a);
      }
    Json::StreamWriterBuilder wb;
    wb["indentation"] = "";
    return Json::writeString (wb, arr);
  }

  /** Claims JSON computed from a game the way the GSP recomputes them.  */
  static std::string ClaimsFromGame (const DungeonGame& game)
  {
    std::vector<int64_t> damages;
    for (int i = 0; i < game.GetPlayerCount (); i++)
      damages.push_back (game.GetDamageDealt (i));
    const auto xp = SplitPool (game.GetXpPool (), damages);
    const auto gold = SplitPool (game.GetKillGoldPool (), damages);
    const char* names[] = {"alice", "bob"};
    std::string out = "[";
    for (int i = 0; i < game.GetPlayerCount (); i++)
      {
        if (i > 0)
          out += ",";
        out += R"({"p": ")" + std::string (names[i]) + R"(", "survived": )"
             + (game.HasPlayerExited (i) ? "true" : "false")
             + R"(, "xp": )" + std::to_string (xp[i])
             + R"(, "gold": )" + std::to_string (game.GetTotalGold (i) + gold[i])
             + R"(, "kills": )" + std::to_string (game.GetTotalKills (i)) + "}";
      }
    return out + "]";
  }

};

TEST_F (CoopSettleTests, HappyPathWaitOut)
{
  /* Sanity: a wait-only run really produces the zero claims.  */
  auto game = BuildCoopGame ();
  const auto log = WaitRounds (3);
  for (const auto& la : log)
    ASSERT_TRUE (game.ProcessAction (la.actor, la.action));
  ASSERT_FALSE (game.HasPlayerExited (0));
  ASSERT_EQ (game.GetTotalXp (0) + game.GetTotalXp (1), 0);

  /* Bob consents to the log; alice settles with it.  */
  Confirm ("bob", LogHash (1, log));
  Settle ("alice", ZeroClaims (), MergedLogJson (log));

  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "completed");
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_results` WHERE `visit_id` = 1"), 2);

  /* A non-exited settle is a forfeit: banked as a death for both.  */
  EXPECT_EQ (QueryInt (
    "SELECT `deaths` FROM `players` WHERE `name` = 'alice'"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT `deaths` FROM `players` WHERE `name` = 'bob'"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT `visits_completed` FROM `players` WHERE `name` = 'bob'"), 1);

  /* Consent rows are cleared with the settlement.  */
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `settle_confirms` WHERE `visit_id` = 1"), 0);
}

TEST_F (CoopSettleTests, HappyPathCompactLog)
{
  /* The same 3 wait rounds as HappyPathWaitOut, sent in the compact
     string encoding; the hash bob confirmed is over the expanded log.  */
  const auto log = WaitRounds (3);
  Confirm ("bob", LogHash (1, log), log.size ());
  Settle ("alice", ZeroClaims (), R"("0:w;1:w;0:w;1:w;0:w;1:w")");

  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "completed");
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_results` WHERE `visit_id` = 1"), 2);
}

TEST_F (CoopSettleTests, MalformedCompactLogRejected)
{
  const auto log = WaitRounds (3);
  Confirm ("bob", LogHash (1, log), log.size ());
  /* Missing actor prefix on a merged log.  */
  Settle ("alice", ZeroClaims (), R"("w*6")");
  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");
}

TEST_F (CoopSettleTests, SettleWithoutConfirmRejected)
{
  const auto log = WaitRounds (3);
  Settle ("alice", ZeroClaims (), MergedLogJson (log));

  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_results` WHERE `visit_id` = 1"), 0);
}

TEST_F (CoopSettleTests, ConfirmHashMismatchRejected)
{
  const auto log = WaitRounds (3);
  Confirm ("bob", std::string (64, 'a'));
  Settle ("alice", ZeroClaims (), MergedLogJson (log));

  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");
}

TEST_F (CoopSettleTests, ForgedLogRejected)
{
  /* Bob consents to a 3-round log; alice submits a different one.  Even a
     log whose claims would verify must be rejected when it is not the log
     the partner signed off on.  */
  Confirm ("bob", LogHash (1, WaitRounds (3)));
  Settle ("alice", ZeroClaims (), MergedLogJson (WaitRounds (4)));

  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");
}

TEST_F (CoopSettleTests, InflatedClaimsRejected)
{
  const auto log = WaitRounds (3);
  Confirm ("bob", LogHash (1, log));
  Settle ("alice", R"([
    {"p": "alice", "survived": false, "xp": 999, "gold": 500, "kills": 9},
    {"p": "bob", "survived": false, "xp": 0, "gold": 0, "kills": 0}])",
    MergedLogJson (log));

  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");
  EXPECT_EQ (QueryInt (
    "SELECT `xp` FROM `players` WHERE `name` = 'alice'"), 0);
  EXPECT_EQ (QueryInt (
    "SELECT `gold` FROM `players` WHERE `name` = 'alice'"), 0);
}

TEST_F (CoopSettleTests, ResultsMustCoverAllParticipants)
{
  const auto log = WaitRounds (3);
  Confirm ("bob", LogHash (1, log));
  Settle ("alice",
          R"([{"p": "alice", "survived": false, "xp": 0, "gold": 0,
               "kills": 0}])",
          MergedLogJson (log));

  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");
}

TEST_F (CoopSettleTests, OutOfTurnLogRejected)
{
  /* Two consecutive actions by participant 0 violate the round structure;
     the replay stops early and the settlement is rejected even though the
     partner confirmed this exact (malformed) log.  */
  std::vector<LoggedAction> log;
  Action wait;
  wait.type = Action::Type::Wait;
  log.push_back ({0, wait});
  log.push_back ({0, wait});

  Confirm ("bob", LogHash (1, log), log.size ());
  Settle ("alice", ZeroClaims (), MergedLogJson (log));

  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");
}

TEST_F (CoopSettleTests, NonParticipantCannotSettle)
{
  RegisterPlayer ("eve");
  const auto log = WaitRounds (3);
  Confirm ("bob", LogHash (1, log));
  Settle ("eve", ZeroClaims (), MergedLogJson (log));

  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");
}

TEST_F (CoopSettleTests, CannotSettleOpenVisit)
{
  /* Eve opens a fresh visit that never fills up.  */
  RegisterPlayer ("eve");
  ProcessMove ("eve", R"({"d": {"depth": 1, "dir": "north"}})",
               400, "seed456");
  Execute ("UPDATE `segments` SET `confirmed` = 1, `max_players` = 2"
           " WHERE `world_x` = 0 AND `world_y` = 1");
  /* Only a duel still waits in a lobby (coop spec section 12).  */
  ProcessMove ("eve", R"({"v": {"dir": "north", "mode": "duel"}})", 450);

  ProcessMove ("eve", R"({"s": {"id": 2, "results": [
    {"p": "eve", "survived": false, "xp": 0, "gold": 0, "kills": 0}],
    "actions": []}})", 451);

  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 2"), "open");
}

/* ************************************************************************** */

/**
 * Abandonment settles (spec section 11): the survivor continues alone
 * from the partner's last checkpoint once it has gone stale.
 */
class CoopAbandonTests : public CoopSettleTests
{

protected:

  static constexpr unsigned WINDOW = MoveProcessor::ABANDON_WINDOW_BLOCKS;

  /** Bob checkpoints 2 wait rounds (4 actions) at height 400.  */
  std::vector<LoggedAction> Checkpoint ()
  {
    const auto prefix = WaitRounds (2);
    Confirm ("bob", LogHash (1, prefix), prefix.size (), 400);
    return prefix;
  }

  /** The game after the prefix with bob marked absent.  */
  DungeonGame AfterPrefix (const std::vector<LoggedAction>& prefix)
  {
    auto game = BuildCoopGame ();
    for (const auto& la : prefix)
      EXPECT_TRUE (game.ProcessAction (la.actor, la.action));
    game.MarkAbsent (1);
    return game;
  }

};

TEST_F (CoopAbandonTests, SurvivorSettlesFromStaleCheckpoint)
{
  const auto prefix = Checkpoint ();
  auto game = AfterPrefix (prefix);
  auto merged = prefix;
  for (const auto& la : WalkToGate (game))
    merged.push_back (la);
  ASSERT_TRUE (game.HasPlayerExited (0));

  Settle ("alice", ClaimsFromGame (game), FullLogJson (merged),
          400 + WINDOW, prefix.size ());

  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "completed");
  EXPECT_EQ (QueryInt (
    "SELECT `survived` FROM `visit_results`"
    " WHERE `visit_id` = 1 AND `name` = 'alice'"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT `survived` FROM `visit_results`"
    " WHERE `visit_id` = 1 AND `name` = 'bob'"), 0);
  EXPECT_EQ (QueryInt (
    "SELECT `deaths` FROM `players` WHERE `name` = 'bob'"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT `deaths` FROM `players` WHERE `name` = 'alice'"), 0);

  /* Traversal invariant: the survivor is left standing on the far side of
     the gate she walked out of, out of any run.  Here only the hub exists
     next to (1, 0), so any other gate leaves her standing in the segment
     she just cleared.  */
  const std::string exitGate = QueryString (
    "SELECT COALESCE(`exit_gate`, '') FROM `visit_results`"
    " WHERE `visit_id` = 1 AND `name` = 'alice'");
  ASSERT_FALSE (exitGate.empty ());
  const SegmentKey beyond = Neighbour (SegmentKey (1, 0), exitGate);
  EXPECT_EQ (PlayerSegment ("alice"),
             beyond.IsHub () ? beyond : SegmentKey (1, 0));
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 0);
}

TEST_F (CoopAbandonTests, FreshCheckpointCannotBeAbandoned)
{
  const auto prefix = Checkpoint ();
  auto game = AfterPrefix (prefix);
  auto merged = prefix;
  for (const auto& la : WalkToGate (game))
    merged.push_back (la);

  /* One block short of the window.  */
  Settle ("alice", ClaimsFromGame (game), FullLogJson (merged),
          400 + WINDOW - 1, prefix.size ());
  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");

  /* Bob is alive after all and checkpoints again: the clock restarts.  */
  const auto longer = WaitRounds (3);
  Confirm ("bob", LogHash (1, longer), longer.size (), 400 + WINDOW - 1);
  Settle ("alice", ClaimsFromGame (game), FullLogJson (merged),
          400 + WINDOW + 5, prefix.size ());
  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");
}

TEST_F (CoopAbandonTests, SuffixMayNotContainPartnerActions)
{
  const auto prefix = Checkpoint ();
  auto merged = prefix;
  Action wait;
  wait.type = Action::Type::Wait;
  merged.push_back ({0, wait});
  merged.push_back ({1, wait});

  Settle ("alice", ZeroClaims (), FullLogJson (merged),
          400 + WINDOW, prefix.size ());
  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");
}

TEST_F (CoopAbandonTests, CheckpointLengthMustMatchSoloFrom)
{
  const auto prefix = Checkpoint ();   /* bob's confirm covers 4 actions */
  auto merged = prefix;
  Action wait;
  wait.type = Action::Type::Wait;
  merged.push_back ({0, wait});

  /* Claiming the checkpoint was 2 actions long: wrong length and wrong
     hash for the 2-action prefix.  */
  Settle ("alice", ZeroClaims (), FullLogJson (merged), 400 + WINDOW, 2);
  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");
}

TEST_F (CoopAbandonTests, ConfirmsOnlyMoveForward)
{
  const auto prefix = Checkpoint ();   /* 4 actions at height 400 */
  const auto shorter = WaitRounds (1);
  Confirm ("bob", LogHash (1, shorter), shorter.size (), 410);

  EXPECT_EQ (QueryInt (
    "SELECT `len` FROM `settle_confirms`"
    " WHERE `visit_id` = 1 AND `name` = 'bob'"), 4);
  EXPECT_EQ (QueryInt (
    "SELECT `height` FROM `settle_confirms`"
    " WHERE `visit_id` = 1 AND `name` = 'bob'"), 400);
}

TEST_F (CoopAbandonTests, AbsentPartnerIsSkippedByEngine)
{
  auto game = BuildCoopGame ();
  Action wait;
  wait.type = Action::Type::Wait;

  /* Mid-round: alice acted, it is bob's turn; bob vanishes.  The round
     closes (monsters act) and it is alice's turn again.  */
  ASSERT_TRUE (game.ProcessAction (0, wait));
  ASSERT_EQ (game.NextActor (), 1);
  game.MarkAbsent (1);
  EXPECT_TRUE (game.IsPlayerAbsent (1));
  EXPECT_FALSE (game.IsPlayerActive (1));
  EXPECT_EQ (game.NextActor (), 0);
  EXPECT_FALSE (game.IsGameOver ());

  /* Bob can no longer act; alice plays on solo.  */
  EXPECT_FALSE (game.ProcessAction (1, wait));
  EXPECT_TRUE (game.ProcessAction (0, wait));
  EXPECT_EQ (game.NextActor (), 0);

  /* Nothing was logged for the absence itself.  */
  EXPECT_EQ (game.GetMergedLog ().size (), 2u);
}

TEST_F (CoopSettleTests, CoopVisitNeedsConfirmedSegment)
{
  /* Eve discovers a segment but nobody confirms it: opening a co-op visit
     there is rejected (spec section 8).  */
  RegisterPlayer ("eve");
  ProcessMove ("eve", R"({"d": {"depth": 1, "dir": "north"}})",
               400, "seed456");
  ProcessMove ("eve", R"({"v": {"dir": "north"}})", 450);

  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 1);
}

/* ************************************************************************** */

/**
 * Join in progress (SPEC_multiplayer_coop.md section 12): a co-op run is
 * live from the host's `v`, a neighbour may walk in at any point, and the
 * host's next checkpoint pins the action at which they appear.
 */
class CoopJoinInProgressTests : public CoopSettleTests
{

protected:

  void SetUp () override
  {
    RegisterPlayer ("alice");
    RegisterPlayer ("bob");
    ProcessMove ("alice", R"({"d": {"depth": 3, "dir": "east"}})",
                 200, "seed123");
    Execute ("UPDATE `segments` SET `confirmed` = 1, `max_players` = 2"
             " WHERE `world_x` = 1 AND `world_y` = 0");
    ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300);
  }

  /** `n` waits by participant `actor`.  */
  static std::vector<LoggedAction> Waits (const int actor, const int n)
  {
    std::vector<LoggedAction> log;
    Action wait;
    wait.type = Action::Type::Wait;
    for (int k = 0; k < n; k++)
      log.push_back ({actor, wait});
    return log;
  }

  static std::vector<LoggedAction> Concat (std::vector<LoggedAction> a,
                                           const std::vector<LoggedAction>& b)
  {
    a.insert (a.end (), b.begin (), b.end ());
    return a;
  }

  int64_t JoinedAt (const std::string& name)
  {
    return QueryInt ("SELECT `joined_at_action` FROM `visit_participants`"
                     " WHERE `visit_id` = 1 AND `name` = '" + name + "'");
  }

  std::string Status ()
  {
    return QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1");
  }

  int64_t Results ()
  {
    return QueryInt (
      "SELECT COUNT(*) FROM `visit_results` WHERE `visit_id` = 1");
  }
};

TEST_F (CoopJoinInProgressTests, RunNobodyJoinsIsASoloRun)
{
  /* No lobby, no partner, no confirms: the host settles alone.  */
  const auto log = Waits (0, 3);
  Settle ("alice", R"([
      {"p": "alice", "survived": false, "xp": 0, "gold": 0, "kills": 0}])",
          MergedLogJson (log), 310);

  EXPECT_EQ (Status (), "completed");
  EXPECT_EQ (Results (), 1);
}

TEST_F (CoopJoinInProgressTests, JoinWalksInAtHostsNextCheckpoint)
{
  /* Alice has played 4 actions off-chain when Bob's join lands.  */
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);
  EXPECT_EQ (JoinedAt ("bob"), -1);

  const auto prefix = Waits (0, 4);
  Confirm ("alice", LogHash (1, prefix), 4, 302);
  EXPECT_EQ (JoinedAt ("bob"), 4);

  /* Bob gets an implicit opening confirm at the same point.  */
  EXPECT_EQ (QueryInt ("SELECT `len` FROM `settle_confirms`"
                       " WHERE `visit_id` = 1 AND `name` = 'bob'"), 4);
  EXPECT_EQ (QueryInt ("SELECT `implicit` FROM `settle_confirms`"
                       " WHERE `visit_id` = 1 AND `name` = 'bob'"), 1);

  /* From there they play two-a-round; Bob consents to the whole log.  */
  const auto log = Concat (prefix, WaitRounds (2));
  Confirm ("bob", LogHash (1, log), log.size (), 303);
  EXPECT_EQ (QueryInt ("SELECT `implicit` FROM `settle_confirms`"
                       " WHERE `visit_id` = 1 AND `name` = 'bob'"), 0);
  Settle ("alice", ZeroClaims (), MergedLogJson (log), 304);

  EXPECT_EQ (Status (), "completed");
  EXPECT_EQ (Results (), 2);
}

TEST_F (CoopJoinInProgressTests, ConfirmsBeforeTheJoinDoNotPinIt)
{
  Confirm ("alice", LogHash (1, Waits (0, 2)), 2, 301);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 302);
  EXPECT_EQ (JoinedAt ("bob"), -1);

  /* A later host confirm in the same block as the join still counts.  */
  Confirm ("alice", LogHash (1, Waits (0, 5)), 5, 302);
  EXPECT_EQ (JoinedAt ("bob"), 5);

  /* Only the first confirm after the join pins it.  */
  Confirm ("alice", LogHash (1, Waits (0, 7)), 7, 303);
  EXPECT_EQ (JoinedAt ("bob"), 5);
}

TEST_F (CoopJoinInProgressTests, LateJoinerSortsAfterTheHost)
{
  /* "aaron" sorts before "alice" by name, but walked in later, so he is
     participant 1 and Alice's checkpointed actions keep index 0.  */
  RegisterPlayer ("aaron");
  ProcessMove ("aaron", R"({"j": {"id": 1, "dir": "east"}})", 301);
  const auto prefix = Waits (0, 3);
  Confirm ("alice", LogHash (1, prefix), 3, 302);
  EXPECT_EQ (JoinedAt ("aaron"), 3);

  const auto log = Concat (prefix, WaitRounds (1));
  Confirm ("aaron", LogHash (1, log), log.size (), 303);
  Settle ("alice", R"([
      {"p": "alice", "survived": false, "xp": 0, "gold": 0, "kills": 0},
      {"p": "aaron", "survived": false, "xp": 0, "gold": 0, "kills": 0}])",
          MergedLogJson (log), 304);

  EXPECT_EQ (Status (), "completed");
  EXPECT_EQ (Results (), 2);
}

TEST_F (CoopJoinInProgressTests, ImplicitConfirmIsNotConsent)
{
  /* The grief this rules out: pin the join and settle at exactly that
     length before the joiner has moved, banking them a forfeit.  */
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);
  const auto prefix = Waits (0, 4);
  Confirm ("alice", LogHash (1, prefix), 4, 302);

  Settle ("alice", ZeroClaims (), MergedLogJson (prefix), 303);
  EXPECT_EQ (Status (), "active");
  EXPECT_EQ (Results (), 0);
}

TEST_F (CoopJoinInProgressTests, NoShowJoinerCanBeAbandoned)
{
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);
  const auto prefix = Waits (0, 4);
  Confirm ("alice", LogHash (1, prefix), 4, 302);

  /* Alice carries on alone from Bob's walk-in once it has gone stale.  */
  const auto log = Concat (prefix, Waits (0, 2));
  const unsigned stale = 302 + MoveProcessor::ABANDON_WINDOW_BLOCKS;
  Settle ("alice", ZeroClaims (), MergedLogJson (log), stale - 1, 4);
  EXPECT_EQ (Status (), "active");

  Settle ("alice", ZeroClaims (), MergedLogJson (log), stale, 4);
  EXPECT_EQ (Status (), "completed");
  EXPECT_EQ (Results (), 2);
}

TEST_F (CoopJoinInProgressTests, PendingJoinerIsReleasedBySettle)
{
  /* Alice walks out before any checkpoint places Bob: he never entered,
     so he gets no result and no penalty, and is free again.  */
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);
  const int64_t bobHp = QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'bob'");

  Settle ("alice", R"([
      {"p": "alice", "survived": false, "xp": 0, "gold": 0, "kills": 0}])",
          MergedLogJson (Waits (0, 3)), 302);

  EXPECT_EQ (Status (), "completed");
  EXPECT_EQ (Results (), 1);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visit_participants`"
                       " WHERE `visit_id` = 1 AND `name` = 'bob'"), 0);
  EXPECT_EQ (QueryInt ("SELECT `hp` FROM `players` WHERE `name` = 'bob'"),
             bobHp);

  /* A claim for him would have been refused: he is not in the run.  */
  RegisterPlayer ("carol");
  ProcessMove ("carol", R"({"v": {"dir": "east"}})", 303);
  ProcessMove ("bob", R"({"j": {"id": 2, "dir": "east"}})", 304);
  Settle ("carol", R"([
      {"p": "carol", "survived": false, "xp": 0, "gold": 0, "kills": 0},
      {"p": "bob", "survived": false, "xp": 0, "gold": 0, "kills": 0}])",
          MergedLogJson (Waits (0, 1)), 305);
  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 2"),
             "active");
}

TEST_F (CoopJoinInProgressTests, JoinTheLogNeverReachesIsReleased)
{
  /* The join is pinned at action 6 but the log Alice settles stops at 4,
     so the replay never reaches the point where Bob walks in.  He was
     never on the board: no consent is asked of him, and he is released
     with no result, exactly like a join that was never pinned.  */
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);
  Confirm ("alice", LogHash (1, Waits (0, 6)), 6, 302);
  const auto log = Waits (0, 4);
  Settle ("alice", R"([
      {"p": "alice", "survived": false, "xp": 0, "gold": 0, "kills": 0}])",
          MergedLogJson (log), 303);

  EXPECT_EQ (Status (), "completed");
  EXPECT_EQ (Results (), 1);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visit_participants`"
                       " WHERE `visit_id` = 1 AND `name` = 'bob'"), 0);
}

TEST_F (CoopJoinInProgressTests, PendingJoinerCanLeaveButNotConfirm)
{
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);

  Confirm ("bob", LogHash (1, {}), 0, 302);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `settle_confirms`"
                       " WHERE `visit_id` = 1 AND `name` = 'bob'"), 0);

  /* The host cannot walk away from a live run this way.  */
  ProcessMove ("alice", R"({"lv": {"id": 1}})", 303);
  EXPECT_EQ (Status (), "active");

  ProcessMove ("bob", R"({"lv": {"id": 1}})", 303);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visit_participants`"
                       " WHERE `visit_id` = 1"), 1);

  /* Once placed, leaving is no longer possible: he is in the log.  */
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 304);
  Confirm ("alice", LogHash (1, Waits (0, 2)), 2, 305);
  ProcessMove ("bob", R"({"lv": {"id": 1}})", 306);
  EXPECT_EQ (JoinedAt ("bob"), 2);
}

TEST_F (CoopJoinInProgressTests, DuelsCannotBeJoinedInProgress)
{
  RegisterPlayer ("carol");
  RegisterPlayer ("dave");
  ProcessMove ("carol", R"({"d": {"depth": 2, "dir": "north"}})",
               310, "seed789");
  Execute ("UPDATE `segments` SET `confirmed` = 1"
           " WHERE `world_x` = 0 AND `world_y` = 1");
  ProcessMove ("carol", R"({"v": {"dir": "north", "mode": "duel"}})", 311);
  ProcessMove ("dave", R"({"j": {"id": 2, "dir": "north"}})", 312);
  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 2"),
             "active");

  /* Even with a seat free, an active duel admits nobody.  */
  Execute ("UPDATE `segments` SET `max_players` = 4"
           " WHERE `world_x` = 0 AND `world_y` = 1");
  ProcessMove ("alice", R"({"j": {"id": 2, "dir": "north"}})", 313);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visit_participants`"
                       " WHERE `visit_id` = 2"), 2);
}

// ============================================================
// Stat allocation tests
// ============================================================

class StatAllocTests : public MoveProcessorTests
{

protected:

  void SetUp () override
  {
    /* Register alice and grant the state a settled level-up would have
       produced (200 XP: level 2, 48 XP remaining, 1 skill point and
       STAT_POINTS_PER_LEVEL = 2 stat points).  Written directly: these
       tests exercise stat allocation, not the settlement protocol.  */
    RegisterPlayer ("alice");
    Execute ("UPDATE `players` SET `level` = 2, `xp` = 48,"
             " `skill_points` = 1, `stat_points` = 2"
             " WHERE `name` = 'alice'");
  }

};

TEST_F (StatAllocTests, AllocateStrength)
{
  ProcessMove ("alice", R"({"as": {"stat": "strength"}})", 300);

  EXPECT_EQ (QueryInt (
    "SELECT `strength` FROM `players` WHERE `name` = 'alice'"), 11);
  EXPECT_EQ (QueryInt (
    "SELECT `stat_points` FROM `players` WHERE `name` = 'alice'"), 1);
}

TEST_F (StatAllocTests, AllocateAllStats)
{
  ProcessMove ("alice", R"({"as": {"stat": "dexterity"}})", 300);
  ProcessMove ("alice", R"({"as": {"stat": "constitution"}})", 301);

  EXPECT_EQ (QueryInt (
    "SELECT `dexterity` FROM `players` WHERE `name` = 'alice'"), 11);
  EXPECT_EQ (QueryInt (
    "SELECT `constitution` FROM `players` WHERE `name` = 'alice'"), 11);
  EXPECT_EQ (QueryInt (
    "SELECT `stat_points` FROM `players` WHERE `name` = 'alice'"), 0);
}

TEST_F (StatAllocTests, NoPointsLeft)
{
  ProcessMove ("alice", R"({"as": {"stat": "strength"}})", 300);
  ProcessMove ("alice", R"({"as": {"stat": "strength"}})", 301);

  /* Third attempt should fail — no points left.  */
  ProcessMove ("alice", R"({"as": {"stat": "strength"}})", 302);

  EXPECT_EQ (QueryInt (
    "SELECT `strength` FROM `players` WHERE `name` = 'alice'"), 12);
  EXPECT_EQ (QueryInt (
    "SELECT `stat_points` FROM `players` WHERE `name` = 'alice'"), 0);
}

TEST_F (StatAllocTests, InvalidStatName)
{
  ProcessMove ("alice", R"({"as": {"stat": "charisma"}})", 300);

  /* All stats unchanged.  */
  EXPECT_EQ (QueryInt (
    "SELECT `stat_points` FROM `players` WHERE `name` = 'alice'"), 2);
}

TEST_F (StatAllocTests, UnregisteredPlayer)
{
  ProcessMove ("nobody", R"({"as": {"stat": "strength"}})", 300);

  /* No crash, just ignored.  */
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `players`"), 1);
}

TEST_F (StatAllocTests, AllocateIntelligence)
{
  ProcessMove ("alice", R"({"as": {"stat": "intelligence"}})", 300);

  EXPECT_EQ (QueryInt (
    "SELECT `intelligence` FROM `players` WHERE `name` = 'alice'"), 11);
}

TEST_F (StatAllocTests, ConstitutionUpdatesMaxHp)
{
  /* Before: con=10, max_hp=100, hp=100 (at max).  */
  EXPECT_EQ (QueryInt (
    "SELECT `max_hp` FROM `players` WHERE `name` = 'alice'"), 100);

  ProcessMove ("alice", R"({"as": {"stat": "constitution"}})", 300);

  /* After: con=11, max_hp=50+11*5=105, hp should also be 105 (was at max).  */
  EXPECT_EQ (QueryInt (
    "SELECT `constitution` FROM `players` WHERE `name` = 'alice'"), 11);
  EXPECT_EQ (QueryInt (
    "SELECT `max_hp` FROM `players` WHERE `name` = 'alice'"), 105);
  EXPECT_EQ (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"), 105);
}

TEST_F (StatAllocTests, ConstitutionDoesNotOverhealDamagedPlayer)
{
  /* Simulate damage: set hp to 50 (max is 100).  */
  Execute ("UPDATE `players` SET `hp` = 50 WHERE `name` = 'alice'");

  ProcessMove ("alice", R"({"as": {"stat": "constitution"}})", 300);

  /* max_hp increases to 105, but hp stays at 50 (was not at max).  */
  EXPECT_EQ (QueryInt (
    "SELECT `max_hp` FROM `players` WHERE `name` = 'alice'"), 105);
  EXPECT_EQ (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"), 50);
}

// ============================================================
// Timeout tests
// ============================================================

TEST_F (MoveProcessorTests, OpenVisitExpires)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 100);
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  /* Only a duel can sit open; a co-op run has no lobby to expire.  */
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel"}})", 150);

  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "open");

  /* Process an empty block at height 150 + 100 = 250 (timeout boundary).  */
  Json::Value empty (Json::arrayValue);
  MoveProcessor proc (GetHandle (), 250, nextVisitId);
  proc.ProcessAll (empty);

  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "expired");

  /* Confirmed segment is still there.  */
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments`"), 1);
}

TEST_F (MoveProcessorTests, OpenVisitNotExpiredYet)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 100);
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel"}})", 150);

  /* One block before timeout — should still be open.  */
  Json::Value empty (Json::arrayValue);
  MoveProcessor proc (GetHandle (), 249, nextVisitId);
  proc.ProcessAll (empty);

  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "open");
}

TEST_F (MoveProcessorTests, ConfirmedActiveVisitDoesNotTimeOut)
{
  RegisterPlayer ("alice");
  RegisterPlayer ("bob");
  RegisterPlayer ("charlie");
  RegisterPlayer ("dave");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 100);
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 150);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 151);
  ProcessMove ("charlie", R"({"j": {"id": 1, "dir": "east"}})", 152);
  ProcessMove ("dave", R"({"j": {"id": 1, "dir": "east"}})", 153);

  /* Visit active at 153.  Even well past any timeout (153 + 1000), a CONFIRMED
     segment's visit must NOT be force-settled: it has no coordinate to release,
     so the players keep their run and resume where they were.  A timeout must
     never relocate you off a confirmed segment.  */
  Json::Value empty (Json::arrayValue);
  MoveProcessor proc (GetHandle (), 2000, nextVisitId);
  proc.ProcessAll (empty);

  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");
  EXPECT_EQ (QueryInt (
    "SELECT `deaths` FROM `players` WHERE `name` = 'alice'"), 0);
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_results` WHERE `visit_id` = 1"), 0);
}

TEST_F (MoveProcessorTests, ActiveVisitNotTimedOutYet)
{
  RegisterPlayer ("alice");
  RegisterPlayer ("bob");
  RegisterPlayer ("charlie");
  RegisterPlayer ("dave");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 100);
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 150);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 151);
  ProcessMove ("charlie", R"({"j": {"id": 1, "dir": "east"}})", 152);
  ProcessMove ("dave", R"({"j": {"id": 1, "dir": "east"}})", 153);

  /* One block before timeout.  */
  Json::Value empty (Json::arrayValue);
  MoveProcessor proc (GetHandle (), 1152, nextVisitId);
  proc.ProcessAll (empty);

  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");
}

// ============================================================
// Item usage tests
// ============================================================

TEST_F (MoveProcessorTests, UseHealthPotion)
{
  RegisterPlayer ("alice");

  /* Damage alice.  */
  Execute ("UPDATE `players` SET `hp` = 50 WHERE `name` = 'alice'");

  /* Alice starts with 3 health potions.  */
  ProcessMove ("alice", R"({"ui": {"item": "health_potion"}})", 200);

  /* health_potion heals 35 HP (from item database): 50 + 35 = 85.  */
  EXPECT_EQ (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"), 85);
  EXPECT_EQ (QueryInt (
    "SELECT `quantity` FROM `inventory`"
    " WHERE `name` = 'alice' AND `item_id` = 'health_potion'"), 2);
}

TEST_F (MoveProcessorTests, UseHealthPotionCapsAtMax)
{
  RegisterPlayer ("alice");

  /* Alice is at 90/100 HP.  Potion heals 35 but should cap at 100.  */
  Execute ("UPDATE `players` SET `hp` = 90 WHERE `name` = 'alice'");
  ProcessMove ("alice", R"({"ui": {"item": "health_potion"}})", 200);

  EXPECT_EQ (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"), 100);
}

TEST_F (MoveProcessorTests, UseHealthPotionNoneLeft)
{
  RegisterPlayer ("alice");
  /* Remove all potions.  */
  Execute ("DELETE FROM `inventory`"
           " WHERE `name` = 'alice' AND `item_id` = 'health_potion'");

  Execute ("UPDATE `players` SET `hp` = 50 WHERE `name` = 'alice'");
  ProcessMove ("alice", R"({"ui": {"item": "health_potion"}})", 200);

  /* HP unchanged — no potion available.  */
  EXPECT_EQ (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"), 50);
}

// The bag cap counts only bag rows: worn gear must not consume capacity,
// otherwise a geared player silently loses room for loot at settlement.
TEST_F (MoveProcessorTests, InventoryCapCountsBagRowsOnly)
{
  RegisterPlayer ("alice");
  const int startBag = CountInventory (GetHandle (), "alice");

  Execute ("INSERT INTO `inventory` (`name`, `item_id`, `quantity`, `slot`)"
           " VALUES ('alice', 'short_sword', 1, 'bag')");
  Execute ("INSERT INTO `inventory` (`name`, `item_id`, `quantity`, `slot`)"
           " VALUES ('alice', 'mace', 1, 'bag')");
  /* A worn piece: must NOT count against the bag cap.  */
  Execute ("INSERT INTO `inventory` (`name`, `item_id`, `quantity`, `slot`)"
           " VALUES ('alice', 'plate_armor', 1, 'body')");

  EXPECT_EQ (CountInventory (GetHandle (), "alice"), startBag + 2);
  EXPECT_EQ (MAX_INVENTORY, 50);
}

// ============================================================
// Equip / Unequip tests
// ============================================================

TEST_F (MoveProcessorTests, EquipConItemUpdatesMaxHp)
{
  RegisterPlayer ("alice");

  /* Base: con=10, max_hp = 50 + 10*5 = 100.
     Iron helmet gives +1 con → effective con=11, max_hp = 50 + 11*5 = 105.  */
  EXPECT_EQ (QueryInt (
    "SELECT `max_hp` FROM `players` WHERE `name` = 'alice'"), 100);

  /* Give alice an iron_helmet in bag.  */
  Execute ("INSERT INTO `inventory` (`name`, `item_id`, `quantity`, `slot`)"
           " VALUES ('alice', 'iron_helmet', 1, 'bag')");

  const int64_t helmetRowid = QueryInt (
    "SELECT `rowid` FROM `inventory`"
    " WHERE `name` = 'alice' AND `item_id` = 'iron_helmet'");

  ProcessMove ("alice",
    R"({"eq": {"rowid": )" + std::to_string (helmetRowid)
    + R"(, "slot": "head"}})", 200);

  EXPECT_EQ (QueryInt (
    "SELECT `max_hp` FROM `players` WHERE `name` = 'alice'"), 105);
  /* HP was at max (100), so it should increase to new max (105).  */
  EXPECT_EQ (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"), 105);

  /* Unequip: max_hp goes back to 100.  */
  ProcessMove ("alice",
    R"({"uq": {"rowid": )" + std::to_string (helmetRowid) + R"(}})", 201);

  EXPECT_EQ (QueryInt (
    "SELECT `max_hp` FROM `players` WHERE `name` = 'alice'"), 100);
  EXPECT_EQ (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"), 100);
}

TEST_F (MoveProcessorTests, EquipItem)
{
  RegisterPlayer ("alice");

  /* Unequip the short_sword first (it starts in weapon slot).  */
  const int64_t swordRowid = QueryInt (
    "SELECT `rowid` FROM `inventory`"
    " WHERE `name` = 'alice' AND `item_id` = 'short_sword'");

  ProcessMove ("alice",
    R"({"uq": {"rowid": )" + std::to_string (swordRowid) + R"(}})", 200);

  EXPECT_EQ (QueryString (
    "SELECT `slot` FROM `inventory` WHERE `rowid` = "
    + std::to_string (swordRowid)), "bag");

  /* Re-equip it.  */
  ProcessMove ("alice",
    R"({"eq": {"rowid": )" + std::to_string (swordRowid)
    + R"(, "slot": "weapon"}})", 201);

  EXPECT_EQ (QueryString (
    "SELECT `slot` FROM `inventory` WHERE `rowid` = "
    + std::to_string (swordRowid)), "weapon");
}

TEST_F (MoveProcessorTests, DiscardRemovesBagItem)
{
  RegisterPlayer ("alice");

  /* Alice starts with 3 health potions in the bag.  */
  const int64_t potionRowid = QueryInt (
    "SELECT `rowid` FROM `inventory`"
    " WHERE `name` = 'alice' AND `item_id` = 'health_potion'");

  ProcessMove ("alice",
    R"({"di": {"rowid": )" + std::to_string (potionRowid) + R"(}})", 200);

  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `inventory` WHERE `rowid` = "
    + std::to_string (potionRowid)), 0);
}

TEST_F (MoveProcessorTests, DiscardEquippedItemRejected)
{
  RegisterPlayer ("alice");

  /* The short_sword starts equipped in the weapon slot; it can't be
     discarded directly (must be unequipped first).  */
  const int64_t swordRowid = QueryInt (
    "SELECT `rowid` FROM `inventory`"
    " WHERE `name` = 'alice' AND `item_id` = 'short_sword'");

  ProcessMove ("alice",
    R"({"di": {"rowid": )" + std::to_string (swordRowid) + R"(}})", 200);

  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `inventory` WHERE `rowid` = "
    + std::to_string (swordRowid)), 1);
}

TEST_F (MoveProcessorTests, DiscardInChannelRejected)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 300);

  const int64_t potionRowid = QueryInt (
    "SELECT `rowid` FROM `inventory`"
    " WHERE `name` = 'alice' AND `item_id` = 'health_potion'");

  /* In a channel, inventory is locked — discard must be rejected.  */
  ProcessMove ("alice",
    R"({"di": {"rowid": )" + std::to_string (potionRowid) + R"(}})", 400);

  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `inventory` WHERE `rowid` = "
    + std::to_string (potionRowid)), 1);
}

// ============================================================
// Directed discover + segment links tests
// ============================================================

TEST_F (MoveProcessorTests, DiscoverWithDirection)
{
  RegisterPlayer ("alice");

  /* Discover from origin (segment 0) going east.  */
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "seed1");

  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments`"), 1);
  /* Provisional.  */
  EXPECT_EQ (QueryInt (
    "SELECT `confirmed` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"), 0);

  /* Gate positions should be stored.  */
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `segment_gates` WHERE `segment_x` = 1 AND `segment_y` = 0"), 4);

  /* Bidirectional link should exist.  */
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `segment_links`"
    " WHERE `from_x` = 0 AND `from_y` = 0 AND `from_direction` = 'east'"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT `to_x` FROM `segment_links`"
    " WHERE `from_x` = 0 AND `from_y` = 0 AND `from_direction` = 'east'"), 1);
}

TEST_F (MoveProcessorTests, DiscoverWithoutDirectionRejected)
{
  RegisterPlayer ("alice");

  /* A segment IS its coordinate, and without a direction there is no
     coordinate to claim: the cell you stand on is already taken.  */
  ProcessMove ("alice", R"({"d": {"depth": 1}})", 200, "seed1");

  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments`"), 0);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segment_gates`"), 0);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segment_links`"), 0);
}

// ============================================================
// Travel tests
// ============================================================

TEST_F (MoveProcessorTests, TravelValid)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");

  /* Confirm the segment so travel is allowed.  */
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  /* Travel east.  */
  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 400, "txtravel");

  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (1, 0));
}

TEST_F (MoveProcessorTests, TravelNoLink)
{
  RegisterPlayer ("alice");

  /* No segments discovered — no links from segment 0.  */
  ProcessMove ("alice", R"({"t": {"dir": "north"}})", 200, "tx1");

  /* Should still be at segment 0.  */
  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (0, 0));
}

TEST_F (MoveProcessorTests, TravelNoLinkFromNonHubStays)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  /* Move to segment 1.  */
  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 400, "tx1");
  ASSERT_EQ (PlayerSegment ("alice"), SegmentKey (1, 0));

  /* Travel north from segment 1 — no link there.  Must stay put, NOT
     teleport back to the hub (segment 0).  */
  ProcessMove ("alice", R"({"t": {"dir": "north"}})", 500, "tx2");
  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (1, 0));
}

TEST_F (MoveProcessorTests, TravelBlockedByZeroHp)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  Execute ("UPDATE `players` SET `hp` = 0 WHERE `name` = 'alice'");

  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 400, "tx1");

  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (0, 0));
}

// ============================================================
// Enter / Exit channel tests
// ============================================================

TEST_F (MoveProcessorTests, EnterAndExitChannel)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");

  /* Confirm the segment.  */
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  /* Travel to segment 1.  */
  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 400, "tx1");
  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (1, 0));

  /* Enter channel.  */
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 500);
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);

  /* A solo active visit should have been created.  */
  /* Channel creates visit 1 (no auto-visit from discover).  */
  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");

  /* Fabricated claims: say we got 999 XP but submit empty actions.
     The GSP replays (empty = no XP), claims don't match → REJECTED.  */
  ProcessMove ("alice", R"({"xc": {"id": 1, "results": {
    "survived": true, "xp": 999, "gold": 999, "kills": 999,
    "hp_remaining": 75
  }, "actions": []}})", 600);

  /* Move rejected — player still in channel, visit still active.  */
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);
  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");

  /* Now submit honest claims matching empty replay (0 everything).  */
  ProcessMove ("alice", R"({"xc": {"id": 1, "results": {
    "survived": false, "xp": 0, "gold": 0, "kills": 0,
    "hp_remaining": 100
  }, "actions": []}})", 601);

  /* Honest submission accepted — channel closed.  */
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 0);
  /* Death respawns at the hub with half HP (max_hp 100 -> 50).  */
  EXPECT_EQ (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"), 50);
  EXPECT_EQ (QueryInt (
    "SELECT `visits_completed` FROM `players` WHERE `name` = 'alice'"), 1);
  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "completed");
}

TEST_F (MoveProcessorTests, ExitChannelCompactProof)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 400, "tx1");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 500);
  ASSERT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);

  /* A malformed compact proof is rejected outright.  */
  ProcessMove ("alice", R"({"xc": {"id": 1, "results": {
    "survived": false, "xp": 0, "gold": 0, "kills": 0
  }, "actions": "m5"}})", 600);
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);

  /* An actor prefix is not allowed on a solo proof.  */
  ProcessMove ("alice", R"({"xc": {"id": 1, "results": {
    "survived": false, "xp": 0, "gold": 0, "kills": 0
  }, "actions": "0:w*3"}})", 601);
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);

  /* Three waits in the compact form replay to a non-exit: honest death
     claim, settled exactly like the JSON-array form.  */
  ProcessMove ("alice", R"({"xc": {"id": 1, "results": {
    "survived": false, "xp": 0, "gold": 0, "kills": 0
  }, "actions": "w*3"}})", 602);
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 0);
  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "completed");
  EXPECT_EQ (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"), 50);
}

TEST_F (MoveProcessorTests, EnterChannelWrongSegment)
{
  RegisterPlayer ("alice");
  RegisterPlayer ("bob");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  /* Bob is at segment 0 and tries to enter segment 1 (not his discovery,
     and he hasn't traveled there).  */
  ProcessMove ("bob", R"({"ec": {"x": 1, "y": 0}})", 400);

  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'bob'"), 0);
}

TEST_F (MoveProcessorTests, ChannelDeathRespawnsAtHalfHp)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");

  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 400, "tx1");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 500);

  /* Honest empty replay claims: survived=false, 0 everything.  */
  ProcessMove ("alice", R"({"xc": {"id": 1, "results": {
    "survived": false, "xp": 0, "gold": 0, "kills": 0
  }, "actions": []}})", 600);

  /* Empty replay = not survived = death counted.  Respawn at the hub
     with half HP (max_hp 100 -> 50) so the player is never bricked at
     0 HP, which would block all subsequent gate-walks.  */
  EXPECT_EQ (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"), 50);
  EXPECT_EQ (QueryInt (
    "SELECT `deaths` FROM `players` WHERE `name` = 'alice'"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 0);

  /* Death penalty: respawn at segment 0 (hub).  */
  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (0, 0));
}

TEST_F (MoveProcessorTests, VoluntaryDeathPrunesProvisionalSegment)
{
  /* Anti-grief: dying voluntarily on a provisional segment frees the
     world coord immediately so the discoverer can't perpetually
     re-enter to hold it hostage.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  /* Segment is provisional (confirmed=0).  */
  EXPECT_EQ (QueryInt (
    "SELECT `confirmed` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"), 0);

  /* Enter and then settle as died (empty replay = honest survived=false).  */
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 300);
  ProcessMove ("alice", R"({"xc": {"id": 1, "results": {
    "survived": false, "xp": 0, "gold": 0, "kills": 0
  }, "actions": []}})", 400);

  /* Segment row is gone, along with its gates and links.  */
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"), 0);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segment_gates`"
                       " WHERE `segment_x` = 1 AND `segment_y` = 0"), 0);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segment_links`"
                       " WHERE (`from_x` = 1 AND `from_y` = 0) OR (`to_x` = 1 AND `to_y` = 0)"), 0);

  /* Player respawned at hub, lost gold (death penalty unchanged).  */
  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (0, 0));
}

TEST_F (MoveProcessorTests, VoluntaryDeathDoesNotPruneConfirmed)
{
  /* If the segment was already confirmed, a death exit must NOT delete
     it — confirmed segments are permanent.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 400, "tx1");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 500);

  ProcessMove ("alice", R"({"xc": {"id": 1, "results": {
    "survived": false, "xp": 0, "gold": 0, "kills": 0
  }, "actions": []}})", 600);

  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT `confirmed` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"), 1);
}

TEST_F (MoveProcessorTests, SurvivalConfirmsSegment)
{
  /* The provisional → confirmed transition fires only on survived=true.
     Exercise it for real: discover a segment, then submit an honest
     winning run.  The proof is generated by driving the actual
     DungeonGame to a gate (PlayToGate); the GSP replays the same
     actions deterministically (DungeonGame::Replay == Create + actions)
     and must confirm the segment.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");

  /* Pre-test: segment is provisional.  */
  EXPECT_EQ (QueryInt (
    "SELECT `confirmed` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"), 0);

  /* Buff alice so the run reliably survives depth 1.  The proof is
     generated against these exact stats, so replay stays consistent.  */
  Execute ("UPDATE `players` SET `level` = 5, `strength` = 18,"
           " `dexterity` = 15, `constitution` = 20, `hp` = 200,"
           " `max_hp` = 200 WHERE `name` = 'alice'");

  /* Read the same inputs the GSP will replay with.  */
  const std::string seed = QueryString (
    "SELECT `seed` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0");
  const int depth = static_cast<int> (QueryInt (
    "SELECT `depth` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"));
  const auto stats = ComputePlayerStats (GetHandle (), "alice");
  const int hp = static_cast<int> (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"));
  const int maxHp = static_cast<int> (QueryInt (
    "SELECT `max_hp` FROM `players` WHERE `name` = 'alice'"));
  DungeonGame::PotionList potions;
  for (const auto& [pid, pqty] : GetPlayerPotions (GetHandle (), "alice"))
    potions.push_back ({pid, pqty});

  /* Generate a winning proof.  */
  const auto game = PlayToGate (seed, depth, stats, hp, maxHp, potions,
                               {}, "", "", false,
                               RunSalt (1, "blk300"));
  ASSERT_TRUE (game.HasSurvived ())
    << "AI failed to reach a gate for seed=" << seed << " depth=" << depth;

  /* Build the xc move carrying the claimed (replay-matching) results
     plus the full action proof.  */
  Json::Value xc (Json::objectValue);
  xc["id"] = 1;
  Json::Value res (Json::objectValue);
  res["survived"] = game.HasSurvived ();
  res["xp"] = static_cast<Json::Int64> (game.GetTotalXp ());
  res["gold"] = static_cast<Json::Int64> (game.GetTotalGold ());
  res["kills"] = static_cast<Json::Int64> (game.GetTotalKills ());
  res["hp_remaining"] = game.GetPlayerHp ();
  xc["results"] = res;
  xc["actions"] = ActionLogToJson (game.GetActionLog ());
  Json::Value move (Json::objectValue);
  move["xc"] = xc;
  Json::StreamWriterBuilder wb;
  wb["indentation"] = "";
  const std::string moveStr = Json::writeString (wb, move);

  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 300);
  EXPECT_EQ (QueryString (
    "SELECT `started_hash` FROM `visits` WHERE `id` = 1"), "blk300");

  /* The same honest run, played without the visit's salt, is the run the
     segment would have had before item 19: it is not this visit's run.
     (Its claims differ, so a proof of it would be refused; the real one
     below is accepted.)  */
  {
    const auto unsalted = PlayToGate (seed, depth, stats, hp, maxHp, potions);
    EXPECT_NE (ActionLogToJson (unsalted.GetActionLog ()),
               ActionLogToJson (game.GetActionLog ()));
  }

  ProcessMove ("alice", moveStr, 400);

  /* Segment survived the run and is now confirmed (permanent).  */
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT `confirmed` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"), 1);
  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "completed");
}

TEST_F (MoveProcessorTests, SurvivalHealScalesWithSegmentClearance)
{
  /* The survival heal is no longer a flat 30% for any surviving exit: it
     scales with how much of the segment the run actually cleared, so
     walking straight back out of the gate you came in by stops paying for
     it (checklist item 21).  This drives a REAL settlement rather than the
     formula alone, because the heal is applied in SQL during banking.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  /* Same buff as SurvivalConfirmsSegment so the run reliably survives,
     but with headroom under max_hp: at full HP both the scaled heal and
     the old flat one clamp at the cap, which would hide the difference
     this test exists to show.  */
  Execute ("UPDATE `players` SET `level` = 5, `strength` = 18,"
           " `dexterity` = 15, `constitution` = 20, `hp` = 200,"
           " `max_hp` = 400 WHERE `name` = 'alice'");

  const std::string seed = QueryString (
    "SELECT `seed` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0");
  const int depth = static_cast<int> (QueryInt (
    "SELECT `depth` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"));
  const auto stats = ComputePlayerStats (GetHandle (), "alice");
  const int hp = static_cast<int> (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"));
  const int maxHp = static_cast<int> (QueryInt (
    "SELECT `max_hp` FROM `players` WHERE `name` = 'alice'"));
  DungeonGame::PotionList potions;
  for (const auto& [pid, pqty] : GetPlayerPotions (GetHandle (), "alice"))
    potions.push_back ({pid, pqty});

  const auto game = PlayToGate (seed, depth, stats, hp, maxHp, potions,
                               {}, "", "", false,
                               RunSalt (1, "blk300"));
  ASSERT_TRUE (game.HasSurvived ());

  /* A beeline to the gate kills only what stands in the way, so this
     fixture exercises the SCALED path.  If this ever fails, the run now
     clears three quarters of the segment and the fixture needs replacing
     with a lazier one -- the assertion below would otherwise silently
     become a test of the full-heal path.  */
  const int slain = game.GetMonstersSlain ();
  const int spawned = game.GetMonsterCount ();
  const int64_t healPct = SurvivalHealPercent (slain, spawned);
  ASSERT_LT (healPct, MoveProcessor::SURVIVAL_HEAL_PERCENT)
      << "run cleared " << slain << " of " << spawned
      << " monsters, so it no longer exercises the scaled heal";

  Json::Value xc (Json::objectValue);
  xc["id"] = 1;
  Json::Value res (Json::objectValue);
  res["survived"] = game.HasSurvived ();
  res["xp"] = static_cast<Json::Int64> (game.GetTotalXp ());
  res["gold"] = static_cast<Json::Int64> (game.GetTotalGold ());
  res["kills"] = static_cast<Json::Int64> (game.GetTotalKills ());
  res["hp_remaining"] = game.GetPlayerHp ();
  xc["results"] = res;
  xc["actions"] = ActionLogToJson (game.GetActionLog ());
  Json::Value move (Json::objectValue);
  move["xc"] = xc;
  Json::StreamWriterBuilder wb;
  wb["indentation"] = "";

  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 300);
  ProcessMove ("alice", Json::writeString (wb, move), 400);

  ASSERT_EQ (QueryInt (
    "SELECT `survived` FROM `visit_results` WHERE `visit_id` = 1"), 1);

  /* Banked HP is the HP the replay left, plus the SCALED heal, capped.
     The old flat 30% would have paid more.  */
  const int64_t expected = std::min<int64_t> (
      maxHp, game.GetPlayerHp () + static_cast<int64_t> (maxHp) * healPct / 100);
  EXPECT_EQ (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"), expected);

  const int64_t flatHeal = std::min<int64_t> (
      maxHp,
      game.GetPlayerHp ()
        + static_cast<int64_t> (maxHp) * MoveProcessor::SURVIVAL_HEAL_PERCENT
            / 100);
  ASSERT_LT (flatHeal, maxHp)
      << "fixture has no headroom under max_hp, so the two heals clamp to "
      << "the same value and the comparison below proves nothing";
  EXPECT_LT (expected, flatHeal);
}

TEST_F (MoveProcessorTests, WinningRunPersistsLootAndConsumesPotions)
{
  /* A surviving run applies the replay-derived inventory delta: items
     picked up are added to the bag and potions drunk are deducted.  The
     loot is computed from the GSP's own replay, never trusted from the
     client.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");

  Execute ("UPDATE `players` SET `level` = 5, `strength` = 18,"
           " `dexterity` = 15, `constitution` = 20, `hp` = 200,"
           " `max_hp` = 200 WHERE `name` = 'alice'");

  const std::string seed = QueryString (
    "SELECT `seed` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0");
  const int depth = static_cast<int> (QueryInt (
    "SELECT `depth` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"));
  const auto stats = ComputePlayerStats (GetHandle (), "alice");
  const int hp = static_cast<int> (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"));
  const int maxHp = static_cast<int> (QueryInt (
    "SELECT `max_hp` FROM `players` WHERE `name` = 'alice'"));
  DungeonGame::PotionList potions;
  for (const auto& [pid, pqty] : GetPlayerPotions (GetHandle (), "alice"))
    potions.push_back ({pid, pqty});

  const auto game = PlayToGate (seed, depth, stats, hp, maxHp, potions,
                               {}, "", "", false,
                               RunSalt (1, "blk300"));
  ASSERT_TRUE (game.HasSurvived ());

  Json::Value xc (Json::objectValue);
  xc["id"] = 1;
  Json::Value res (Json::objectValue);
  res["survived"] = game.HasSurvived ();
  res["xp"] = static_cast<Json::Int64> (game.GetTotalXp ());
  res["gold"] = static_cast<Json::Int64> (game.GetTotalGold ());
  res["kills"] = static_cast<Json::Int64> (game.GetTotalKills ());
  res["hp_remaining"] = game.GetPlayerHp ();
  xc["results"] = res;
  xc["actions"] = ActionLogToJson (game.GetActionLog ());
  Json::Value move (Json::objectValue);
  move["xc"] = xc;
  Json::StreamWriterBuilder wb;
  wb["indentation"] = "";
  const std::string moveStr = Json::writeString (wb, move);

  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 300);
  ProcessMove ("alice", moveStr, 400);

  /* Tally the replay's collected loot.  The collected list is seeded with
     the starting potions, so the final on-chain health-potion count must
     equal the count remaining in the run (starting + picked up - drunk).  */
  int lootHealthPotions = 0;
  std::map<std::string, int> lootFinds;
  for (const auto& c : game.GetLoot ())
    {
      if (c.itemId == "health_potion")
        lootHealthPotions += c.quantity;
      else
        lootFinds[c.itemId] += c.quantity;
    }

  EXPECT_EQ (QueryInt (
    "SELECT COALESCE(SUM(`quantity`), 0) FROM `inventory`"
    " WHERE `name` = 'alice' AND `item_id` = 'health_potion'"
    " AND `slot` = 'bag'"), lootHealthPotions)
    << "health-potion count should reflect run pickups minus drinks";

  /* Every non-potion item the run collected is now in the bag.  */
  for (const auto& [itemId, qty] : lootFinds)
    EXPECT_GT (QueryInt (
      "SELECT COALESCE(SUM(`quantity`), 0) FROM `inventory`"
      " WHERE `name` = 'alice' AND `item_id` = '" + itemId + "'"
      " AND `slot` = 'bag'"), 0)
      << "find not persisted on a winning exit: " << itemId;
}

TEST_F (MoveProcessorTests, EquipMidRunChangesOutcomeAndPersistsLoadout)
{
  /* A mid-run equip is a recorded action in the settlement proof: the GSP
     replays it against the player's on-chain entry inventory, and the
     resulting (attack-boosted) run must both differ from the no-equip run
     and verify.  On acceptance the final loadout is persisted so the gear
     the player finished the run holding is now equipped on-chain.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");

  Execute ("UPDATE `players` SET `level` = 5, `strength` = 18,"
           " `dexterity` = 15, `constitution` = 20, `hp` = 200,"
           " `max_hp` = 200 WHERE `name` = 'alice'");

  /* Bank a strong weapon (battle_axe: +10 attack vs short_sword's +5) in
     the bag so alice can swap into it during the run.  */
  Execute ("INSERT INTO `inventory` (`name`, `item_id`, `quantity`, `slot`)"
           " VALUES ('alice', 'battle_axe', 1, 'bag')");
  const int64_t axeRow = QueryInt (
    "SELECT `rowid` FROM `inventory`"
    " WHERE `name` = 'alice' AND `item_id` = 'battle_axe'");
  const int64_t swordRow = QueryInt (
    "SELECT `rowid` FROM `inventory`"
    " WHERE `name` = 'alice' AND `item_id` = 'short_sword'");

  /* Read the exact inputs the GSP replays with.  */
  const std::string seed = QueryString (
    "SELECT `seed` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0");
  const int depth = static_cast<int> (QueryInt (
    "SELECT `depth` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"));
  const auto stats = ComputePlayerStats (GetHandle (), "alice");
  const int hp = static_cast<int> (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"));
  const int maxHp = static_cast<int> (QueryInt (
    "SELECT `max_hp` FROM `players` WHERE `name` = 'alice'"));
  DungeonGame::PotionList potions;
  for (const auto& [pid, pqty] : GetPlayerPotions (GetHandle (), "alice"))
    potions.push_back ({pid, pqty});

  DungeonGame::EntryInventory entryInv;
  {
    sqlite3_stmt* s;
    sqlite3_prepare_v2 (GetHandle (),
      "SELECT `rowid`, `item_id`, `slot` FROM `inventory`"
      " WHERE `name` = 'alice' ORDER BY `rowid`",
      -1, &s, nullptr);
    while (sqlite3_step (s) == SQLITE_ROW)
      {
        EntryInventoryItem it;
        it.rowid = sqlite3_column_int64 (s, 0);
        it.itemId = reinterpret_cast<const char*> (sqlite3_column_text (s, 1));
        it.slot = reinterpret_cast<const char*> (sqlite3_column_text (s, 2));
        entryInv.push_back (it);
      }
    sqlite3_finalize (s);
  }

  /* Honest baseline run WITHOUT the equip.  */
  const auto baseGame = PlayToGate (seed, depth, stats, hp, maxHp, potions,
                               {}, "", "", false,
                               RunSalt (1, "blk300"));
  ASSERT_TRUE (baseGame.HasSurvived ());

  /* Same run but equipping the battle_axe as the first action.  */
  std::vector<Action> proof;
  {
    Action eq;
    eq.type = Action::Type::Equip;
    eq.rowid = axeRow;
    eq.slot = "weapon";
    proof.push_back (eq);
  }
  for (const auto& a : baseGame.GetActionLog ())
    proof.push_back (a);

  const auto equipGame = DungeonGame::Replay (seed, depth, stats, hp, maxHp,
                                               potions, proof, {}, "", entryInv,
                                               RunSalt (1, "blk300"));

  /* The equip (extra turn + higher attack) changed the deterministic
     outcome relative to the baseline.  */
  const bool differs =
      baseGame.HasSurvived () != equipGame.HasSurvived ()
      || baseGame.GetTotalXp () != equipGame.GetTotalXp ()
      || baseGame.GetTotalGold () != equipGame.GetTotalGold ()
      || baseGame.GetTotalKills () != equipGame.GetTotalKills ()
      || baseGame.GetPlayerHp () != equipGame.GetPlayerHp ()
      || baseGame.GetExitGate () != equipGame.GetExitGate ();
  EXPECT_TRUE (differs) << "equip did not change the run outcome";

  /* Submit the equip proof with its replay-derived (honest) results.  */
  Json::Value xc (Json::objectValue);
  xc["id"] = 1;
  Json::Value res (Json::objectValue);
  res["survived"] = equipGame.HasSurvived ();
  res["xp"] = static_cast<Json::Int64> (equipGame.GetTotalXp ());
  res["gold"] = static_cast<Json::Int64> (equipGame.GetTotalGold ());
  res["kills"] = static_cast<Json::Int64> (equipGame.GetTotalKills ());
  res["hp_remaining"] = equipGame.GetPlayerHp ();
  xc["results"] = res;
  xc["actions"] = ActionLogToJson (proof);
  Json::Value move (Json::objectValue);
  move["xc"] = xc;
  Json::StreamWriterBuilder wb;
  wb["indentation"] = "";
  const std::string moveStr = Json::writeString (wb, move);

  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 300);
  ProcessMove ("alice", moveStr, 400);

  /* Accepted: the visit is completed (a rejected proof leaves it active).  */
  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "completed");

  /* Final loadout persisted: battle_axe is now equipped in the weapon slot
     and the displaced short_sword sits in the bag.  */
  EXPECT_EQ (QueryString (
    "SELECT `slot` FROM `inventory` WHERE `rowid` = "
    + std::to_string (axeRow)), "weapon");
  EXPECT_EQ (QueryString (
    "SELECT `slot` FROM `inventory` WHERE `rowid` = "
    + std::to_string (swordRow)), "bag");
}

TEST_F (MoveProcessorTests, EquipPhantomRowidRejectsSettlement)
{
  /* A proof that equips a rowid the player does not own must fail replay
     (the equip returns false, truncating the action stream), so the
     claimed results cannot match and the whole settlement is rejected.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");

  Execute ("UPDATE `players` SET `level` = 5, `strength` = 18,"
           " `dexterity` = 15, `constitution` = 20, `hp` = 200,"
           " `max_hp` = 200 WHERE `name` = 'alice'");

  const std::string seed = QueryString (
    "SELECT `seed` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0");
  const int depth = static_cast<int> (QueryInt (
    "SELECT `depth` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"));
  const auto stats = ComputePlayerStats (GetHandle (), "alice");
  const int hp = static_cast<int> (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"));
  const int maxHp = static_cast<int> (QueryInt (
    "SELECT `max_hp` FROM `players` WHERE `name` = 'alice'"));
  DungeonGame::PotionList potions;
  for (const auto& [pid, pqty] : GetPlayerPotions (GetHandle (), "alice"))
    potions.push_back ({pid, pqty});

  /* Honest winning results, but the proof begins with a phantom equip.  */
  const auto baseGame = PlayToGate (seed, depth, stats, hp, maxHp, potions,
                               {}, "", "", false,
                               RunSalt (1, "blk300"));
  ASSERT_TRUE (baseGame.HasSurvived ());

  Json::Value actions (Json::arrayValue);
  {
    Json::Value eq (Json::objectValue);
    eq["type"] = "equip";
    eq["rowid"] = static_cast<Json::Int64> (999999);  /* not owned */
    eq["slot"] = "weapon";
    actions.append (eq);
  }
  for (const auto& a : ActionLogToJson (baseGame.GetActionLog ()))
    actions.append (a);

  Json::Value xc (Json::objectValue);
  xc["id"] = 1;
  Json::Value res (Json::objectValue);
  res["survived"] = baseGame.HasSurvived ();
  res["xp"] = static_cast<Json::Int64> (baseGame.GetTotalXp ());
  res["gold"] = static_cast<Json::Int64> (baseGame.GetTotalGold ());
  res["kills"] = static_cast<Json::Int64> (baseGame.GetTotalKills ());
  res["hp_remaining"] = baseGame.GetPlayerHp ();
  xc["results"] = res;
  xc["actions"] = actions;
  Json::Value move (Json::objectValue);
  move["xc"] = xc;
  Json::StreamWriterBuilder wb;
  wb["indentation"] = "";
  const std::string moveStr = Json::writeString (wb, move);

  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 300);
  ProcessMove ("alice", moveStr, 400);

  /* Rejected: the visit is still active (settlement did not apply).  */
  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "active");
}

TEST_F (MoveProcessorTests, ForceSettleTimeoutPrunesProvisional)
{
  /* If a player abandons a channel (no settlement) and the solo
     timeout (200 blocks) fires, the provisional segment must also be
     pruned to release its world coord.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 300);

  /* Advance past 300 + SOLO_VISIT_ACTIVE_TIMEOUT (200).  */
  /* Any block height beyond started_height + 200 triggers force-settle.  */
  ProcessMove ("alice", R"({"r": {}})", 501);  /* arbitrary tick */

  /* Pruning the segment takes its runs with it: the place never existed,
     so neither did the visits to it (and a future segment at this same
     coordinate must not inherit them).  */
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visits` WHERE `id` = 1"), 0);
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_participants` WHERE `visit_id` = 1"), 0);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"), 0);
  /* A timeout is not a death: the player is returned to the hub, out of
     channel, with NO HP penalty (hp stays 100) and no death count.  The
     provisional segment is still pruned (anti-grief).  */
  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (0, 0));
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 0);
  EXPECT_EQ (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"), 100);
  EXPECT_EQ (QueryInt (
    "SELECT `deaths` FROM `players` WHERE `name` = 'alice'"), 0);
}

TEST_F (MoveProcessorTests, ForceSettleDoesNotPruneConfirmed)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 400, "tx1");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 500);

  /* Force-settle by advancing height.  */
  ProcessMove ("alice", R"({"r": {}})", 701);

  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT `confirmed` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"), 1);
}

TEST_F (MoveProcessorTests, ChannelDeathAppliesGoldPenalty)
{
  RegisterPlayer ("alice");
  /* Give alice 100 gold to start — she should end up with 75.  */
  Execute ("UPDATE `players` SET `gold` = 100 WHERE `name` = 'alice'");

  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 400, "tx1");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 500);

  /* Die with 0 gold gained — 100 * 0.75 = 75.  */
  ProcessMove ("alice", R"({"xc": {"id": 1, "results": {
    "survived": false, "xp": 0, "gold": 0, "kills": 0
  }, "actions": []}})", 600);

  EXPECT_EQ (QueryInt (
    "SELECT `gold` FROM `players` WHERE `name` = 'alice'"), 75);
  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (0, 0));
}


// ============================================================
// Edge case: overworld blocked while in channel
// ============================================================

TEST_F (MoveProcessorTests, TravelBlockedWhileInChannel)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");

  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 400, "tx1");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 500);

  /* Try to travel while in channel — should be blocked.  */
  ProcessMove ("alice", R"({"t": {"dir": "west"}})", 501, "tx2");
  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (1, 0));
}

TEST_F (MoveProcessorTests, UseItemBlockedWhileInChannel)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");

  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 400, "tx1");

  Execute ("UPDATE `players` SET `hp` = 50 WHERE `name` = 'alice'");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 500);

  /* Try to use potion while in channel — blocked.  */
  ProcessMove ("alice", R"({"ui": {"item": "health_potion"}})", 501);
  EXPECT_EQ (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"), 50);
}

TEST_F (MoveProcessorTests, DiscoverBlockedWhileInChannel)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");

  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 400, "tx1");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 500);

  /* Try to discover while in channel — blocked.  */
  ProcessMove ("alice", R"({"d": {"depth": 2, "dir": "north"}})", 501, "s2");
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments`"), 1);
}

TEST_F (MoveProcessorTests, DiscoverAlreadyLinkedDirection)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");

  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  /* Try to discover east again — already linked.  */
  ProcessMove ("alice", R"({"d": {"depth": 2, "dir": "east"}})", 400, "s2");
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments`"), 1);
}

TEST_F (MoveProcessorTests, ChannelExitWithLoot)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");

  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 400, "tx1");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 500);

  /* Honest empty replay claims.  */
  ProcessMove ("alice", R"({"xc": {"id": 1, "results": {
    "survived": false, "xp": 0, "gold": 0, "kills": 0
  }, "actions": []}})", 600);

  /* Empty replay = no loot collected.  */
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `loot_claims` WHERE `visit_id` = 1"), 0);

  /* Channel should be closed.  */
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 0);
}

TEST_F (MoveProcessorTests, DeadPlayerCanHealThenTravel)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");

  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  /* Set HP to 0.  */
  Execute ("UPDATE `players` SET `hp` = 0 WHERE `name` = 'alice'");

  /* Can't travel with 0 HP.  */
  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 400, "tx1");
  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (0, 0));

  /* Use potion to heal (works even at 0 HP — not in channel).
     health_potion heals 35 HP.  */
  ProcessMove ("alice", R"({"ui": {"item": "health_potion"}})", 401);
  EXPECT_EQ (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"), 35);

  /* Now can travel.  */
  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 402, "tx2");
  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (1, 0));
}

// ============================================================
// Inventory limit
// ============================================================

TEST_F (MoveProcessorTests, InventoryLimitOnChannelExit)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");

  /* Confirm the segment.  */
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  /* Travel to segment and enter channel.  */
  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 400, "tx1");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 500);

  /* Fill alice's inventory to 19 items (she has 3 starting items).  */
  for (int i = 0; i < 16; i++)
    Execute ("INSERT INTO `inventory` (`name`, `item_id`, `quantity`, `slot`)"
             " VALUES ('alice', 'junk_" + std::to_string (i) + "', 1, 'bag')");

  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `inventory` WHERE `name` = 'alice'"), 19);

  /* Honest empty replay claims.  */
  ProcessMove ("alice", R"({"xc": {"id": 1, "results": {
    "survived": false, "xp": 0, "gold": 0, "kills": 0
  }, "actions": []}})", 600);

  /* Empty replay = no loot added. Inventory unchanged at 19.  */
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `inventory` WHERE `name` = 'alice'"), 19);

  /* No loot claims from empty replay.  */
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `loot_claims` WHERE `visit_id` = 1"), 0);
}

// ============================================================
// Malicious / attack vector tests
// ============================================================

TEST_F (MoveProcessorTests, FabricatedXpRejected)
{
  /* Claim 999 XP with empty actions — should be rejected.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 300);

  ProcessMove ("alice", R"({"xc": {"id": 1, "results": {
    "survived": true, "xp": 999, "gold": 0, "kills": 0
  }, "actions": []}})", 400);

  /* Rejected — still in channel.  */
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT `xp` FROM `players` WHERE `name` = 'alice'"), 0);
}

TEST_F (MoveProcessorTests, FabricatedLootRejected)
{
  /* Claim loot with empty actions — should be rejected.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 300);

  ProcessMove ("alice", R"({"xc": {"id": 1, "results": {
    "survived": true, "xp": 0, "gold": 0, "kills": 0,
    "loot": [{"item": "battle_axe", "n": 1}]
  }, "actions": []}})", 400);

  /* Rejected — still in channel, no loot in inventory.  */
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `inventory`"
    " WHERE `name` = 'alice' AND `item_id` = 'battle_axe'"), 0);
}

TEST_F (MoveProcessorTests, FabricatedSurvivalRejected)
{
  /* Claim survived with empty actions — replay says not survived.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 300);

  ProcessMove ("alice", R"({"xc": {"id": 1, "results": {
    "survived": true, "xp": 0, "gold": 0, "kills": 0
  }, "actions": []}})", 400);

  /* Rejected — empty actions means game didn't end, survived=false.  */
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);
}

TEST_F (MoveProcessorTests, NonDiscovererCannotEnterProvisional)
{
  /* Bob tries to enter alice's provisional segment.  */
  RegisterPlayer ("alice");
  RegisterPlayer ("bob");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");

  ProcessMove ("bob", R"({"ec": {"x": 1, "y": 0}})", 300);

  /* Rejected — bob is not the discoverer and segment is provisional.  */
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'bob'"), 0);
}

TEST_F (MoveProcessorTests, CannotTravelToProvisionalSegment)
{
  RegisterPlayer ("alice");
  RegisterPlayer ("bob");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");

  /* Bob tries to travel to unconfirmed segment.  */
  ProcessMove ("bob", R"({"t": {"dir": "east"}})", 300, "tx1");

  EXPECT_EQ (PlayerSegment ("bob"), SegmentKey (0, 0));
}

TEST_F (MoveProcessorTests, DiscoveryCooldownPreventsSpam)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");

  /* Immediate second discover — blocked by cooldown.  */
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "north"}})", 201, "s2");
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments`"), 1);

  /* 10 blocks later — still blocked.  */
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "north"}})", 210, "s3");
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments`"), 1);

  /* After cooldown (50 blocks) — allowed (different direction).  */
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "north"}})", 251, "s4");
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments`"), 2);
}

TEST_F (MoveProcessorTests, XcWithoutActionsRejected)
{
  /* Submit xc without actions array — parser should reject.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 300);

  /* Missing "actions" field entirely.  */
  ProcessMove ("alice", R"({"xc": {"id": 1, "results": {
    "survived": false, "xp": 0, "gold": 0, "kills": 0
  }}})", 400);

  /* Rejected — still in channel.  */
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);
}

TEST_F (MoveProcessorTests, DoubleEnterChannelRejected)
{
  /* Try to enter channel while already in one.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 300);

  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);

  /* Second enter — rejected.  */
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 301);

  /* Still exactly 1 active visit.  */
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visits` WHERE `status` = 'active'"), 1);
}

// ============================================================
// Gate-walk (gw): atomic settle + transit + enter-channel
// ============================================================

TEST_F (MoveProcessorTests, GateWalkFromHubToUnexplored)
{
  /* Alice at hub.  Walks east into an unexplored direction →
     should discover a new provisional segment and enter its channel
     in a single move.  */
  RegisterPlayer ("alice");

  ProcessMove ("alice", R"({"gw": {"dir": "east"}})", 200, "tx1");

  /* New segment created (provisional).  */
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT `confirmed` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"), 0);
  EXPECT_EQ (QueryString (
    "SELECT `discoverer` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"), "alice");

  /* Alice is in the new segment's channel.  */
  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (1, 0));
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);

  /* Active solo visit at the new segment.  */
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visits`"
    " WHERE `segment_x` = 1 AND `segment_y` = 0"
    " AND `status` = 'active' AND `initiator` = 'alice'"), 1);

  /* Discovery cooldown updated.  */
  EXPECT_EQ (QueryInt (
    "SELECT `last_discover_height` FROM `players` WHERE `name` = 'alice'"),
    200);

  /* The visit records the gate alice entered through: she walked east, so
     she came in through the new segment's WEST gate.  */
  EXPECT_EQ (QueryString (
    "SELECT `entry_direction` FROM `visits`"
    " WHERE `segment_x` = 1 AND `segment_y` = 0"), "west");

  /* Discovered from the hub (no gates) → unconstrained layout.  */
  EXPECT_EQ (QueryInt (
    "SELECT `constraint_dir` IS NULL FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"), 1);
}

TEST_F (MoveProcessorTests, EnterChannelHasNoEntryDirection)
{
  /* Entering via `ec` (no direction) spawns at the room centre, so the
     visit's entry_direction must be NULL.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "tx1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 300, "tx2");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 360);

  EXPECT_EQ (QueryInt (
    "SELECT `entry_direction` IS NULL FROM `visits`"
    " WHERE `initiator` = 'alice'"
    "   AND `segment_x` = 1 AND `segment_y` = 0"), 1);
}

TEST_F (MoveProcessorTests, DiscoveryStoresAlignmentConstraint)
{
  /* Segment discovered from the hub is unconstrained; a segment discovered
     from a non-hub neighbour stores the shared gate's direction so replay
     and the frontend can rebuild the same constrained layout.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "tx1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 300, "tx2");
  ProcessMove ("alice", R"({"d": {"depth": 2, "dir": "east"}})", 360, "tx3");

  /* Seg 1 (from hub) unconstrained.  */
  EXPECT_EQ (QueryInt (
    "SELECT `constraint_dir` IS NULL FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"), 1);
  /* Seg 2 (east of seg 1) aligns its WEST gate to seg 1's east gate.  */
  EXPECT_EQ (QueryString (
    "SELECT `constraint_dir` FROM `segments` WHERE `world_x` = 2 AND `world_y` = 0"), "west");
}

TEST_F (MoveProcessorTests, GateWalkFromHubToOwnProvisional)
{
  /* Alice discovered east at block 200; now she walks east again from
     the hub.  Since the link already exists, no new segment is created,
     and gw should just enter the existing provisional segment's channel.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "tx1");

  /* Now gw east — should enter the existing provisional segment.  */
  ProcessMove ("alice", R"({"gw": {"dir": "east"}})", 260);

  /* No second segment created.  */
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments`"), 1);

  /* Alice in channel at segment 1.  */
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);
  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (1, 0));
}

TEST_F (MoveProcessorTests, GateWalkFromHubToConfirmedNeighbour)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "tx1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  /* Bob (a different player) walks east from hub into alice's confirmed
     segment.  No discoverer-privilege issue because segment is confirmed.  */
  RegisterPlayer ("bob");
  ProcessMove ("bob", R"({"gw": {"dir": "east"}})", 260);

  EXPECT_EQ (PlayerSegment ("bob"), SegmentKey (1, 0));
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'bob'"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visits`"
    " WHERE `segment_x` = 1 AND `segment_y` = 0"
    " AND `status` = 'active' AND `initiator` = 'bob'"), 1);
}

TEST_F (MoveProcessorTests, GateWalkToOthersProvisionalRejected)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "tx1");
  /* Segment stays provisional (confirmed=0).  */

  RegisterPlayer ("bob");
  ProcessMove ("bob", R"({"gw": {"dir": "east"}})", 260);

  /* Bob NOT in channel — gw rejected because target is provisional and
     bob is not the discoverer.  */
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'bob'"), 0);
  EXPECT_EQ (PlayerSegment ("bob"), SegmentKey (0, 0));
}

TEST_F (MoveProcessorTests, GateWalkWithDiscoveryCooldownRejected)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "tx1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  /* Travel to seg 1 so we can attempt another discover from there.  */
  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 400, "tx2");

  /* Within cooldown window (< 50 blocks since last_discover) →
     attempting to gw into an unexplored direction should be rejected.  */
  ProcessMove ("alice", R"({"gw": {"dir": "east"}})", 240);

  /* No new segment, alice not in channel.  */
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments`"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 0);
}

TEST_F (MoveProcessorTests, GateWalkToOccupiedCoordRejected)
{
  RegisterPlayer ("alice");
  /* alice discovers east → seg 1 at (1, 0).  */
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "tx1");

  RegisterPlayer ("bob");
  /* bob at hub.  His "east" would also land at (1,0) — UNIQUE conflict.  */
  ProcessMove ("bob", R"({"gw": {"dir": "east"}})", 300);

  /* Wait — bob's "east from hub" finds the existing link to seg 1
     (alice already linked hub-east → seg 1).  So actually this is
     "walk into existing provisional segment owned by alice".
     bob is NOT the discoverer, so gw is rejected.
     This test exercises the "target exists, not yours" path with the
     same setup as GateWalkToOthersProvisionalRejected.

     To genuinely exercise UNIQUE-coord rejection, we need bob at a
     position where his target world coord matches someone else's
     existing segment.  Confirmed alice's seg 1 at (1,0), have bob
     discover north from hub → seg 2 at (0,1).  Then bob travels back
     to hub and tries to discover east — but east is unexplored from
     hub.  Skip this for now; the GateTraversalTests cover UNIQUE.  */
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'bob'"), 0);
}

TEST_F (MoveProcessorTests, GateWalkFromDungeonToConfirmedNeighbour)
{
  RegisterPlayer ("alice");
  /* Build two linked segments: 1 east of hub (confirmed), 2 east of 1
     (confirmed). Then alice enters seg 1 channel and gw's east into 2.  */
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "tx1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 300, "tx2");
  ProcessMove ("alice", R"({"d": {"depth": 2, "dir": "east"}})", 360, "tx3");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 2 AND `world_y` = 0");
  /* Walk back to seg 1 and enter its channel for the gw test.  */
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 420);
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);

  /* Honest empty replay claiming survived=true with no actions is a
     replay mismatch — empty replay = died.  So we need an honest
     replay that produces survived=true & exit_gate=east.  Since
     producing that requires a real action log (depends on dungeon
     content), we instead test the rejected-claim path here: a settle
     that doesn't match replay must abort gw with no transit.  */
  ProcessMove ("alice", R"({"gw": {"dir": "east", "settlement": {
    "results": {"survived": true, "xp": 999, "gold": 0, "kills": 0},
    "actions": []
  }}})", 500);

  /* Settlement replay mismatch → entire gw aborted.  Alice still in
     channel at seg 1 (no settlement applied either, since we rejected
     before touching state).  */
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);
  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (1, 0));
}

TEST_F (MoveProcessorTests, DepthIsHubDistanceNotPathLength)
{
  RegisterPlayer ("alice");
  /* Wind a path away from and back toward the hub:
     hub(0,0) -> east seg1(1,0) -> north seg2(1,1) -> west seg3(0,1).
     seg3 is reached in 3 discovery hops but is only 1 step from the hub in
     world coords, so its depth must be 1, not 3.  The claimed depths in the
     moves are deliberately wrong and must be ignored.  */
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "t1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 300, "t2");
  ProcessMove ("alice", R"({"d": {"depth": 2, "dir": "north"}})", 360, "t3");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 1");
  ProcessMove ("alice", R"({"t": {"dir": "north"}})", 420, "t4");
  /* Claim depth 3 (the path length); the stored depth must be the Manhattan
     distance 1 instead, proving the claim is not used for storage.  */
  ProcessMove ("alice", R"({"d": {"depth": 3, "dir": "west"}})", 480, "t5");

  EXPECT_EQ (QueryInt ("SELECT `depth` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"), 1);
  EXPECT_EQ (QueryInt ("SELECT `depth` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 1"), 2);
  /* Discovered via a 3-hop winding path, but 1 step from the hub in coords.  */
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments`"
                       " WHERE `world_x` = 0 AND `world_y` = 1"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT `depth` FROM `segments` WHERE `world_x` = 0 AND `world_y` = 1"), 1);
}

TEST_F (MoveProcessorTests, DeathKnocksBackToPreviousSegmentNotHub)
{
  RegisterPlayer ("alice");
  /* Two confirmed segments: 1 (east of hub), 2 (east of 1).  */
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "tx1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 300, "tx2");
  ProcessMove ("alice", R"({"d": {"depth": 2, "dir": "east"}})", 360, "tx3");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 2 AND `world_y` = 0");

  /* Ensure the 2 -> 1 link exists (the knock-back looks it up by the gate the
     player entered through), then place alice in a live run on segment 2
     entered via its west gate (i.e. she came from segment 1).  */
  Execute ("INSERT OR IGNORE INTO `segment_links`"
           " (`from_x`, `from_y`, `from_direction`,"
           "  `to_x`, `to_y`, `to_direction`)"
           " VALUES (2, 0, 'west', 1, 0, 'east')");
  Execute ("INSERT INTO `visits`"
           " (`id`, `segment_x`, `segment_y`, `initiator`, `status`,"
           "  `created_height`, `started_height`, `entry_direction`)"
           " VALUES (9001, 2, 0, 'alice', 'active', 400, 400, 'west')");
  Execute ("INSERT INTO `visit_participants` (`visit_id`, `name`, `joined_height`)"
           " VALUES (9001, 'alice', 400)");
  Execute ("UPDATE `players` SET `in_channel` = 1,"
           " `current_x` = 2, `current_y` = 0"
           " WHERE `name` = 'alice'");

  /* Die: an empty action log replays as survived=false, so the claim matches
     and the death penalty applies.  */
  ProcessMove ("alice", R"({"xc": {"id": 9001, "results":
    {"survived": false, "xp": 0, "gold": 0, "kills": 0}, "actions": []}})", 500);

  /* Knocked back into a run on segment 1 (the previous segment), NOT the hub.  */
  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (1, 0));
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);
  /* Half-HP death penalty still applied (max_hp 100 -> 50).  */
  EXPECT_EQ (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"), 50);
}

TEST_F (MoveProcessorTests, GateWalkClaimedDeadRejected)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "tx1");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 300);

  /* gw is only for live transitions; claiming survived=false must be
     rejected (player must use xc which applies the death penalty).  */
  ProcessMove ("alice", R"({"gw": {"dir": "east", "settlement": {
    "results": {"survived": false, "xp": 0, "gold": 0, "kills": 0},
    "actions": []
  }}})", 350);

  /* Still in channel, no settlement applied.  */
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);
}

TEST_F (MoveProcessorTests, GateWalkWithSettlementButNotInChannelRejected)
{
  RegisterPlayer ("alice");

  /* alice at hub, NOT in channel, but provides a settlement object →
     reject (shape mismatch).  */
  ProcessMove ("alice", R"({"gw": {"dir": "east", "settlement": {
    "results": {"survived": true, "xp": 0, "gold": 0, "kills": 0},
    "actions": []
  }}})", 200, "tx1");

  /* No segment created, alice still at hub out-of-channel.  */
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments`"), 0);
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 0);
  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (0, 0));
}

TEST_F (MoveProcessorTests, GateWalkInChannelWithoutSettlementRejected)
{
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "tx1");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 300);

  /* In channel but gw has no settlement → reject.  */
  ProcessMove ("alice", R"({"gw": {"dir": "east"}})", 350);

  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);
}

TEST_F (MoveProcessorTests, TransitGateWalkFromConfirmedSegment)
{
  /* Free transit between confirmed segments: re-entering a confirmed
     segment and walking back out a gate is a plain transit, no settlement,
     no penalty.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 300);
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 400);
  ASSERT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);

  /* Transit-only gate-walk west, back to the hub.  */
  ProcessMove ("alice", R"({"gw": {"dir": "west", "transit": true}})", 500);

  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (0, 0));
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 0);
  /* No death penalty and no settlement results from a free transit.  */
  EXPECT_EQ (QueryInt (
    "SELECT `deaths` FROM `players` WHERE `name` = 'alice'"), 0);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visit_results`"), 0);
}

TEST_F (MoveProcessorTests, GateWalkFromConfirmedSegmentBanksLoot)
{
  /* Re-running an already-CONFIRMED segment the player does NOT own and
     gate-walking out with a survived proof must BANK the replay-derived
     loot (items picked up minus potions drunk) while still transiting to
     the neighbour — no penalty, no prune.  This is the loot-loss fix: the
     old transit-only path discarded everything collected on a re-run.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");

  /* Confirm the segment and hand ownership to someone else, so alice is a
     pure re-runner (not the discoverer).  */
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");
  Execute ("UPDATE `segments` SET `discoverer` = 'bob'"
           " WHERE `world_x` = 1 AND `world_y` = 0");

  /* Buff alice so the run reliably survives depth 1.  Stats are read back
     for the proof so the replay stays consistent.  */
  Execute ("UPDATE `players` SET `level` = 5, `strength` = 18,"
           " `dexterity` = 15, `constitution` = 20, `hp` = 200,"
           " `max_hp` = 200 WHERE `name` = 'alice'");

  /* Travel onto the confirmed segment (allowed for anyone) and enter it.  */
  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 300, "s2");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 400);
  ASSERT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);

  const std::string seed = QueryString (
    "SELECT `seed` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0");
  const int depth = static_cast<int> (QueryInt (
    "SELECT `depth` FROM `segments` WHERE `world_x` = 1 AND `world_y` = 0"));
  const auto stats = ComputePlayerStats (GetHandle (), "alice");
  const int hp = static_cast<int> (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = 'alice'"));
  const int maxHp = static_cast<int> (QueryInt (
    "SELECT `max_hp` FROM `players` WHERE `name` = 'alice'"));
  DungeonGame::PotionList potions;
  for (const auto& [pid, pqty] : GetPlayerPotions (GetHandle (), "alice"))
    potions.push_back ({pid, pqty});

  const auto game = PlayToGate (seed, depth, stats, hp, maxHp, potions,
                               {}, "", "", false,
                               RunSalt (1, "blk400"));
  ASSERT_TRUE (game.HasSurvived ());
  const std::string exitDir = game.GetExitGate ();
  ASSERT_FALSE (exitDir.empty ());

  /* Build the gate-walk carrying a real, replay-matching settlement, in the
     direction of the gate the run actually exited through.  */
  Json::Value settlement (Json::objectValue);
  Json::Value res (Json::objectValue);
  res["survived"] = game.HasSurvived ();
  res["xp"] = static_cast<Json::Int64> (game.GetTotalXp ());
  res["gold"] = static_cast<Json::Int64> (game.GetTotalGold ());
  res["kills"] = static_cast<Json::Int64> (game.GetTotalKills ());
  settlement["results"] = res;
  settlement["actions"] = ActionLogToJson (game.GetActionLog ());
  Json::Value gw (Json::objectValue);
  gw["dir"] = exitDir;
  gw["settlement"] = settlement;
  Json::Value move (Json::objectValue);
  move["gw"] = gw;
  Json::StreamWriterBuilder wb;
  wb["indentation"] = "";
  const std::string moveStr = Json::writeString (wb, move);

  /* Run the gate-walk far past the discovery cooldown so, whatever gate the
     run exited through, the transit resolves (into the hub, an existing
     neighbour, or a fresh discovery) rather than being blocked.  */
  ProcessMove ("alice", moveStr, 5000);

  /* The settlement path ran (the free-transit path writes NO visit_results):
     visit 1 is completed and recorded as a survival.  */
  EXPECT_EQ (QueryString (
    "SELECT `status` FROM `visits` WHERE `id` = 1"), "completed");
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_results`"
    " WHERE `visit_id` = 1 AND `survived` = 1"), 1)
    << "confirmed-source survived gate-walk must record a settlement";

  /* alice transited OFF the source segment (did not stay stranded on it).
     Whichever gate the run exited through, she is no longer at (1, 0).  */
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `players`"
    " WHERE `name` = 'alice' AND `current_x` = 1 AND `current_y` = 0"), 0);

  /* The replay-derived loot delta was banked into alice's inventory.  */
  int lootHealthPotions = 0;
  std::map<std::string, int> lootFinds;
  for (const auto& c : game.GetLoot ())
    {
      if (c.itemId == "health_potion")
        lootHealthPotions += c.quantity;
      else
        lootFinds[c.itemId] += c.quantity;
    }

  EXPECT_EQ (QueryInt (
    "SELECT COALESCE(SUM(`quantity`), 0) FROM `inventory`"
    " WHERE `name` = 'alice' AND `item_id` = 'health_potion'"
    " AND `slot` = 'bag'"), lootHealthPotions)
    << "health-potion count should reflect run pickups minus drinks";

  for (const auto& [itemId, qty] : lootFinds)
    EXPECT_GT (QueryInt (
      "SELECT COALESCE(SUM(`quantity`), 0) FROM `inventory`"
      " WHERE `name` = 'alice' AND `item_id` = '" + itemId + "'"
      " AND `slot` = 'bag'"), 0)
      << "loot not banked on a confirmed-source gate-walk: " << itemId;
}

TEST_F (MoveProcessorTests, TransitGateWalkFromConfirmedBanksNoLoot)
{
  /* The complement of the loot-banking case: a BARE crossing of a confirmed
     segment (no settlement proof) still transits for free and still banks
     nothing — no visit_results, no loot_claims, inventory untouched.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  const int64_t invBefore = QueryInt (
    "SELECT COUNT(*) FROM `inventory` WHERE `name` = 'alice'");

  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 300);
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 400);
  ASSERT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);

  /* Plain transit back to the hub: no settlement attached.  */
  ProcessMove ("alice", R"({"gw": {"dir": "west", "transit": true}})", 500);

  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (0, 0));
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 0);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visit_results`"), 0);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `loot_claims`"), 0);
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `inventory` WHERE `name` = 'alice'"), invBefore)
    << "a bare confirmed-segment crossing must not change inventory";
}

TEST_F (MoveProcessorTests, TransitGateWalkFromProvisionalRejected)
{
  /* Transit-leave is not allowed from a provisional segment — that would
     let a discoverer bail without confirming, the anti-grief case.  */
  RegisterPlayer ("alice");
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "s1");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 300);
  ASSERT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);

  ProcessMove ("alice", R"({"gw": {"dir": "west", "transit": true}})", 400);

  /* Rejected: still in the channel, still on segment 1.  */
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);
  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (1, 0));
}

TEST_F (MoveProcessorTests, GateWalkToUnlinkedConfirmedNeighbourTransits)
{
  /* Two CONFIRMED segments sit at adjacent coords with NO segment_links
     row between them (discovered independently from different parents).
     Gate-walking from one toward the other must be a FREE TRANSIT into it
     AND must create the missing bidirectional link so future traversal is
     direct.  This is the trapped-player bug fix.  */
  RegisterPlayer ("alice");

  /* alice discovers east -> seg 1 at (1,0); confirm it.  */
  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "tx1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  /* Independently-discovered confirmed seg 2 at (2,0) with NO link to 1.  */
  Execute (
    "INSERT INTO `segments`"
    " (`world_x`, `world_y`, `discoverer`, `seed`, `depth`,"
    "  `created_height`, `confirmed`)"
    " VALUES (2, 0, 'bob', 'seed-b', 2, 100, 1)");

  /* Sanity: no link between 1 and 2 in either direction.  */
  ASSERT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `segment_links`"
    " WHERE (`from_x` = 1 AND `to_x` = 2)"
    "    OR (`from_x` = 2 AND `to_x` = 1)"), 0);

  /* alice travels to seg 1 and enters its channel.  */
  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 300, "tx2");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 400);
  ASSERT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);
  ASSERT_EQ (PlayerSegment ("alice"), SegmentKey (1, 0));

  /* Free transit east into the unlinked confirmed neighbour.  */
  ProcessMove ("alice", R"({"gw": {"dir": "east", "transit": true}})", 500);

  /* alice is now in seg 2's channel.  */
  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (2, 0));
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visits`"
    " WHERE `segment_x` = 2 AND `segment_y` = 0"
    " AND `status` = 'active' AND `initiator` = 'alice'"), 1);

  /* The missing bidirectional link now exists: 1 -east-> 2 and 2 -west-> 1.  */
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `segment_links`"
    " WHERE `from_x` = 1 AND `from_y` = 0 AND `from_direction` = 'east'"
    "   AND `to_x` = 2 AND `to_y` = 0 AND `to_direction` = 'west'"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `segment_links`"
    " WHERE `from_x` = 2 AND `from_y` = 0 AND `from_direction` = 'west'"
    "   AND `to_x` = 1 AND `to_y` = 0 AND `to_direction` = 'east'"), 1);
}

TEST_F (MoveProcessorTests, GateWalkToUnlinkedOthersProvisionalRejected)
{
  /* The target coord holds ANOTHER player's PROVISIONAL segment (no link).
     The provisional-access rule still applies: only the discoverer may
     enter, so alice's gate-walk is rejected and state is unchanged.  */
  RegisterPlayer ("alice");

  ProcessMove ("alice", R"({"d": {"depth": 1, "dir": "east"}})", 200, "tx1");
  Execute ("UPDATE `segments` SET `confirmed` = 1 WHERE `world_x` = 1 AND `world_y` = 0");

  ProcessMove ("alice", R"({"t": {"dir": "east"}})", 300, "tx2");
  ProcessMove ("alice", R"({"ec": {"x": 1, "y": 0}})", 400);
  ASSERT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);

  /* Bob's provisional seg 2 at (2,0), no link to seg 1.  Inserted just
     before the gate-walk with a recent created_height so the provisional
     pruner in ProcessTimeouts does not remove it first.  */
  Execute (
    "INSERT INTO `segments`"
    " (`world_x`, `world_y`, `discoverer`, `seed`, `depth`,"
    "  `created_height`, `confirmed`)"
    " VALUES (2, 0, 'bob', 'seed-b', 2, 500, 0)");

  ProcessMove ("alice", R"({"gw": {"dir": "east", "transit": true}})", 500);

  /* Rejected: alice unchanged (still in seg 1's channel), no link created.  */
  EXPECT_EQ (PlayerSegment ("alice"), SegmentKey (1, 0));
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `segment_links`"
    " WHERE (`from_x` = 1 AND `to_x` = 2)"
    "    OR (`from_x` = 2 AND `to_x` = 1)"), 0);
}

TEST_F (MoveProcessorTests, GateWalkWithZeroHpRejected)
{
  RegisterPlayer ("alice");
  Execute ("UPDATE `players` SET `hp` = 0 WHERE `name` = 'alice'");

  ProcessMove ("alice", R"({"gw": {"dir": "east"}})", 200, "tx1");

  /* No segment, no channel.  */
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments`"), 0);
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 0);
}

TEST_F (MoveProcessorTests, GateWalkInvalidDirRejected)
{
  RegisterPlayer ("alice");

  ProcessMove ("alice", R"({"gw": {"dir": "nowhere"}})", 200, "tx1");

  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `segments`"), 0);
}

} // anonymous namespace
} // namespace rog
