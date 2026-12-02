/**
 * Cross-language parity vectors for the multiplayer engine and the
 * settlement layer (SPEC_multiplayer_coop.md section 9).  The TypeScript
 * frontend (src/game/parity_test.ts, runCoopParityVector and friends)
 * replays the IDENTICAL pinned inputs; the canonical summary line printed
 * here must match the frontend's byte-for-byte, and the baked expectations
 * below guard against a silent drift on this side alone.
 */

#include "dungeongame.hpp"
#include "hash.hpp"
#include "moveprocessor.hpp"

#include <gtest/gtest.h>

#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

namespace rog
{
namespace
{

/**
 * Parses the canonical line encoding (spec section 7, one entry per
 * line, or ';'-separated) back into a merged log.  The fixture is pinned
 * in exactly the encoding the consent hash covers, so the same text also
 * exercises the hash.
 */
std::vector<LoggedAction>
ParseCanonicalLog (const std::string& text)
{
  std::vector<LoggedAction> log;
  std::string normalised = text;
  for (auto& c : normalised)
    if (c == ';')
      c = '\n';

  std::istringstream lines (normalised);
  std::string line;
  while (std::getline (lines, line))
    {
      if (line.empty ())
        continue;
      std::istringstream in (line);
      LoggedAction la;
      std::string type;
      in >> la.actor >> type;
      Action& a = la.action;
      if (type == "move")
        {
          a.type = Action::Type::Move;
          in >> a.dx >> a.dy;
        }
      else if (type == "pickup")
        a.type = Action::Type::Pickup;
      else if (type == "use")
        {
          a.type = Action::Type::UseItem;
          in >> a.itemId;
        }
      else if (type == "gate")
        a.type = Action::Type::EnterGate;
      else if (type == "wait")
        a.type = Action::Type::Wait;
      else if (type == "equip")
        {
          a.type = Action::Type::Equip;
          in >> a.rowid >> a.slot;
        }
      else if (type == "unequip")
        {
          a.type = Action::Type::Unequip;
          in >> a.rowid;
        }
      else
        ADD_FAILURE () << "bad canonical log line: " << line;
      log.push_back (la);
    }
  return log;
}

/* Pinned 2-player co-op run (generated once by a scripted greedy policy
   on the TS engine; both sides now replay this exact log).  Seed
   "coop-parity-4", depth 2, no entry gates (so participant 1 takes the
   ring spawn).  It covers every action type: an equip, a wait, potion
   use, raced pickups, kills by both participants, and both exits.  */
constexpr const char* COOP_FIXTURE_SEED = "coop-parity-4";
constexpr int COOP_FIXTURE_DEPTH = 2;
constexpr int64_t COOP_FIXTURE_VISIT_ID = 7;
const char* const COOP_FIXTURE_LOG =
  "0 equip 3 weapon;1 wait;0 move 1 0;1 move 1 0;0 move 1 0;1 move 0 -1;"
  "0 move 1 0;1 move 0 -1;0 move 1 -1;1 move 0 1;0 move 0 -1;1 move 1 1;"
  "0 move 0 -1;1 move 1 1;0 move 0 -1;1 move 1 0;0 use health_potion;"
  "1 move 1 0;0 move 0 -1;1 move 1 0;0 move 1 0;1 move 1 0;0 move 1 0;"
  "1 move 1 0;0 move 1 0;1 move 1 0;0 move 1 0;1 pickup;0 move 1 0;"
  "1 move 1 0;0 move 1 0;1 move 1 0;0 move 1 0;1 move 1 0;0 move 1 0;"
  "1 move 1 0;0 move 1 0;1 move 1 0;0 move 1 0;1 move 1 0;0 move 1 0;"
  "1 move 1 0;0 move 1 0;1 move 1 0;0 move 1 0;1 move 1 0;0 move 1 0;"
  "1 move 1 0;0 move 1 1;1 move 1 0;0 move 1 -1;1 move 1 -1;0 move 1 -1;"
  "1 move 1 -1;0 move 0 -1;1 move 1 -1;0 move 0 -1;1 move 0 -1;0 move 1 0;"
  "1 move 1 -1;0 move 1 -1;1 move 1 -1;0 move 1 -1;1 move 0 -1;0 move 0 -1;"
  "1 move 0 -1;0 move 1 -1;1 move 0 -1;0 move -1 -1;1 move 0 -1;"
  "0 move -1 1;1 move 0 -1;0 move -1 1;1 move 0 -1;0 move -1 1;1 move 0 -1;"
  "0 move -1 1;1 move 0 -1;0 move -1 1;1 move 0 -1;0 move -1 0;1 move 0 1;"
  "0 move -1 1;1 move 0 1;0 move -1 1;1 move 0 1;0 move -1 1;1 move 1 1;"
  "0 move 0 1;1 move 1 1;0 move 0 1;1 move 1 1;0 move 0 1;1 move 1 1;"
  "0 move 0 1;1 move 1 0;0 move 0 1;1 move 1 0;0 move 0 1;1 move 1 0;"
  "0 move 0 1;1 move 1 0;0 move 0 1;1 move 1 0;0 gate;1 move 1 0;"
  "1 use health_potion;1 move 1 0;1 move -1 0;1 move -1 0;1 move -1 0;"
  "1 move -1 0;1 move -1 0;1 move -1 0;1 move -1 0;1 move -1 0;1 move -1 0;"
  "1 move -1 0;1 move -1 0;1 move -1 0;1 move -1 0;1 move -1 1;1 move -1 1;"
  "1 move 0 1;1 move 0 1;1 move 0 1;1 move 0 1;1 move 0 1;1 move 0 1;"
  "1 move 0 1;1 move 0 1;1 gate;";

std::vector<DungeonGame::PlayerSetup>
CoopFixtureSetups ()
{
  DungeonGame::PlayerSetup alice;
  alice.stats.level = 2;
  alice.stats.strength = 10;
  alice.stats.dexterity = 11;
  alice.stats.constitution = 10;
  alice.stats.intelligence = 10;
  alice.stats.equipAttack = 5;
  alice.stats.equipDefense = 2;
  alice.hp = 90;
  alice.maxHp = 100;
  alice.potions = {{"health_potion", 2}};
  alice.inventory = {
    {1, "short_sword", "weapon"},
    {2, "leather_armor", "body"},
    {3, "iron_sword", "bag"},
  };

  DungeonGame::PlayerSetup bob;
  bob.stats.level = 1;
  bob.stats.strength = 12;
  bob.stats.dexterity = 9;
  bob.stats.constitution = 11;
  bob.stats.intelligence = 9;
  bob.stats.equipAttack = 5;
  bob.stats.equipDefense = 2;
  bob.hp = 105;
  bob.maxHp = 105;
  bob.potions = {{"health_potion", 3}};
  bob.inventory = {
    {11, "short_sword", "weapon"},
    {12, "leather_armor", "body"},
  };

  return {alice, bob};
}

TEST (CoopParityTests, CoopRunVector)
{
  const auto log = ParseCanonicalLog (COOP_FIXTURE_LOG);
  ASSERT_EQ (log.size (), 132u);

  auto game = DungeonGame::ReplayMulti (COOP_FIXTURE_SEED, COOP_FIXTURE_DEPTH,
                                         CoopFixtureSetups (), log);

  /* The whole log must replay (a prefix stop means the engines disagree
     on validity somewhere).  */
  ASSERT_EQ (game.GetMergedLog ().size (), log.size ());

  std::vector<int64_t> damages;
  for (int i = 0; i < game.GetPlayerCount (); i++)
    damages.push_back (game.GetDamageDealt (i));
  const auto xpShares = SplitPool (game.GetXpPool (), damages);
  const auto goldShares = SplitPool (game.GetKillGoldPool (), damages);

  /* Canonical summary line, diffed byte-for-byte against the frontend.  */
  std::string line = "PARITY-COOP";
  for (int i = 0; i < game.GetPlayerCount (); i++)
    {
      char buf[256];
      std::snprintf (buf, sizeof (buf),
                     " p%d[survived=%d xp=%lld gold=%lld kills=%d hp=%d"
                     " maxHp=%d dmg=%d exit=%s]",
                     i, game.HasPlayerExited (i) ? 1 : 0,
                     static_cast<long long> (xpShares[i]),
                     static_cast<long long> (game.GetTotalGold (i)
                                             + goldShares[i]),
                     game.GetTotalKills (i), game.GetPlayerHp (i),
                     game.GetPlayerMaxHp (i), game.GetDamageDealt (i),
                     game.GetExitGate (i).c_str ());
      line += buf;
    }
  line += " pools[xp=" + std::to_string (game.GetXpPool ())
        + " gold=" + std::to_string (game.GetKillGoldPool ()) + "]";
  line += " turns=" + std::to_string (game.GetTurnCount ());
  line += " hash=" + SettleLogHash (COOP_FIXTURE_VISIT_ID, log);
  std::printf ("%s\n", line.c_str ());

  /* Baked expectations (confirmed identical on the TS side).  */
  EXPECT_EQ (line,
             "PARITY-COOP"
             " p0[survived=1 xp=44 gold=2 kills=3 hp=95 maxHp=100 dmg=106"
             " exit=south]"
             " p1[survived=1 xp=58 gold=6 kills=3 hp=102 maxHp=105 dmg=137"
             " exit=south]"
             " pools[xp=102 gold=4] turns=132"
             " hash=3d92df40b001849551cc05dd5efc77905a9fe9dc59c92e46313e639425b6ab71");
}

/* Abandonment vector (spec section 11): the first ABSENT_PREFIX actions of
   the co-op fixture, participant 1 marked absent, then participant 0's
   pinned solo continuation to a gate (generated once by the TS greedy
   policy).  */
constexpr int ABSENT_PREFIX = 60;
const char* const ABSENT_SUFFIX_LOG =
  "0 move -1 0;0 move -1 1;0 move -1 0;0 move -1 1;0 move -1 1;0 move -1 1;"
  "0 move 0 1;0 move 0 1;0 move 0 1;0 move 0 1;0 move 0 1;0 move 0 1;"
  "0 move 0 1;0 move 0 1;0 gate;";

TEST (CoopParityTests, AbsentPartnerVector)
{
  const auto full = ParseCanonicalLog (COOP_FIXTURE_LOG);
  const std::vector<LoggedAction> prefix (full.begin (),
                                          full.begin () + ABSENT_PREFIX);
  const auto suffix = ParseCanonicalLog (ABSENT_SUFFIX_LOG);
  ASSERT_EQ (suffix.size (), 15u);

  auto game = DungeonGame::ReplayMulti (COOP_FIXTURE_SEED, COOP_FIXTURE_DEPTH,
                                         CoopFixtureSetups (), prefix);
  ASSERT_EQ (game.GetMergedLog ().size (), prefix.size ());
  game.MarkAbsent (1);
  for (const auto& la : suffix)
    ASSERT_TRUE (game.ProcessAction (la.actor, la.action));
  ASSERT_TRUE (game.IsGameOver ());

  std::vector<int64_t> damages;
  for (int i = 0; i < game.GetPlayerCount (); i++)
    damages.push_back (game.GetDamageDealt (i));
  const auto xpShares = SplitPool (game.GetXpPool (), damages);
  const auto goldShares = SplitPool (game.GetKillGoldPool (), damages);

  std::string line = "PARITY-COOP-ABSENT";
  for (int i = 0; i < game.GetPlayerCount (); i++)
    {
      char buf[256];
      std::snprintf (buf, sizeof (buf),
                     " p%d[survived=%d absent=%d xp=%lld gold=%lld kills=%d"
                     " hp=%d dmg=%d exit=%s]",
                     i, game.HasPlayerExited (i) ? 1 : 0,
                     game.IsPlayerAbsent (i) ? 1 : 0,
                     static_cast<long long> (xpShares[i]),
                     static_cast<long long> (game.GetTotalGold (i)
                                             + goldShares[i]),
                     game.GetTotalKills (i), game.GetPlayerHp (i),
                     game.GetDamageDealt (i), game.GetExitGate (i).c_str ());
      line += buf;
    }
  line += " turns=" + std::to_string (game.GetTurnCount ());
  line += " hash=" + SettleLogHash (COOP_FIXTURE_VISIT_ID,
                                    game.GetMergedLog ());
  std::printf ("%s\n", line.c_str ());

  EXPECT_EQ (line,
             "PARITY-COOP-ABSENT"
             " p0[survived=1 absent=0 xp=43 gold=0 kills=2 hp=95 dmg=101"
             " exit=south]"
             " p1[survived=0 absent=1 xp=0 gold=4 kills=1 hp=105 dmg=1"
             " exit=]"
             " turns=75 hash=fc4fa9c95fa60f93a14798ae4da7a618995deb07f6927ced08521bdcf998c602");
}

/**
 * Same-gate spawn (spec section 2a): two participants who walk into a
 * segment through the SAME gate cannot share the mouth tile.  The first
 * takes it (solo behaviour, unchanged); the second falls through to the
 * ring scan anchored on the mouth.  Pinned on both sides because it
 * changes where a run starts, which is consensus.
 */
TEST (CoopParityTests, SameGateSpawnVector)
{
  auto setups = CoopFixtureSetups ();
  setups[0].entryDir = "south";
  setups[1].entryDir = "south";
  auto game = DungeonGame::CreateMulti ("parity-equip", 3, setups);

  /* Distinct tiles, and neither is a wall.  */
  EXPECT_FALSE (game.GetPlayerX (0) == game.GetPlayerX (1)
                && game.GetPlayerY (0) == game.GetPlayerY (1));

  /* Participant 0 lands exactly where a solo entrant would.  */
  auto solo = DungeonGame::CreateMulti ("parity-equip", 3, {setups[0]});
  EXPECT_EQ (game.GetPlayerX (0), solo.GetPlayerX (0));
  EXPECT_EQ (game.GetPlayerY (0), solo.GetPlayerY (0));

  char buf[128];
  std::snprintf (buf, sizeof (buf),
                 "PARITY-SAMEGATE p0[%d,%d] p1[%d,%d]",
                 game.GetPlayerX (0), game.GetPlayerY (0),
                 game.GetPlayerX (1), game.GetPlayerY (1));
  std::printf ("%s\n", buf);
  EXPECT_EQ (std::string (buf), "PARITY-SAMEGATE p0[14,38] p1[13,37]");
}

/**
 * Mixed entries: one participant through a gate, one with no entry gate
 * (the room centre).  Both anchors are independent, so neither moves.
 */
TEST (CoopParityTests, MixedEntrySpawnVector)
{
  auto setups = CoopFixtureSetups ();
  setups[0].entryDir = "south";
  setups[1].entryDir = "";
  auto game = DungeonGame::CreateMulti ("parity-equip", 3, setups);

  char buf[128];
  std::snprintf (buf, sizeof (buf),
                 "PARITY-MIXEDGATE p0[%d,%d] p1[%d,%d]",
                 game.GetPlayerX (0), game.GetPlayerY (0),
                 game.GetPlayerX (1), game.GetPlayerY (1));
  std::printf ("%s\n", buf);
  EXPECT_EQ (std::string (buf), "PARITY-MIXEDGATE p0[14,38] p1[65,29]");
}

/** Who and what a game starts with: every monster and ground item.  */
std::string
Population (const DungeonGame& game)
{
  std::ostringstream out;
  for (const auto& m : game.GetMonsters ())
    out << m.name << "@" << m.x << "," << m.y << ";";
  out << "|";
  for (const auto& g : game.GetGroundItems ())
    out << g.itemId << "@" << g.x << "," << g.y << "*" << g.quantity << ";";
  return out.str ();
}

/**
 * Fresh per-visit seed (ENGINE_BATCH item 19).  A run salt reseeds only
 * the game stream: the map is the segment's, tile for tile, while the
 * monsters and floor loot come out different.  The pinned line is the
 * salted population, so a TS port that salts differently (or salts the
 * map) shows up here.
 */
TEST (CoopParityTests, FreshVisitSeedVector)
{
  const auto setups = CoopFixtureSetups ();
  const std::string salt = RunSalt (42, "00ab12cd");
  ASSERT_EQ (salt, "42:00ab12cd");

  const auto plain = DungeonGame::CreateMulti (
      COOP_FIXTURE_SEED, COOP_FIXTURE_DEPTH, setups);
  const auto salted = DungeonGame::CreateMulti (
      COOP_FIXTURE_SEED, COOP_FIXTURE_DEPTH, setups, {}, salt);

  for (int y = 0; y < Dungeon::HEIGHT; y++)
    for (int x = 0; x < Dungeon::WIDTH; x++)
      ASSERT_EQ (plain.GetDungeon ().GetTile (x, y),
                 salted.GetDungeon ().GetTile (x, y))
          << "the salt moved the map at " << x << "," << y;
  EXPECT_NE (Population (plain), Population (salted));

  const std::string line = "PARITY-SALT salt=" + salt
      + " monsters=" + std::to_string (salted.GetMonsters ().size ())
      + " items=" + std::to_string (salted.GetGroundItems ().size ())
      + " pop=" + Sha256Hex (Population (salted));
  std::printf ("%s\n", line.c_str ());
  EXPECT_EQ (line,
             "PARITY-SALT salt=42:00ab12cd monsters=12 items=6 "
             "pop=563f3bd74bccf044c6e9202341a81f4d23f16121ae00fcfac3fa55ba81c9ac50");
}

/**
 * Walking past each other (ENGINE_BATCH item 16): bumping an ally swaps
 * the two.  The same-gate spawn above puts participant 1 diagonally next
 * to participant 0; they swap, swap back, and swap again, with a monster
 * pass between rounds.
 */
TEST (CoopParityTests, SwapVector)
{
  auto setups = CoopFixtureSetups ();
  setups[0].entryDir = "south";
  setups[1].entryDir = "south";
  const auto log = ParseCanonicalLog (
      "0 move -1 -1;1 move -1 -1;0 wait;1 move 1 1;");
  auto game = DungeonGame::ReplayMulti ("parity-equip", 3, setups, log);
  ASSERT_EQ (game.GetMergedLog ().size (), log.size ());

  char buf[128];
  std::snprintf (buf, sizeof (buf), "PARITY-COOP-SWAP p0[%d,%d] p1[%d,%d]",
                 game.GetPlayerX (0), game.GetPlayerY (0),
                 game.GetPlayerX (1), game.GetPlayerY (1));
  const std::string line = std::string (buf)
      + " hash=" + SettleLogHash (COOP_FIXTURE_VISIT_ID, log);
  std::printf ("%s\n", line.c_str ());
  EXPECT_EQ (line,
             "PARITY-COOP-SWAP p0[13,37] p1[14,38] "
             "hash=5590f7f7df70c542ca6e80451827516e70309780489848b5c5b6e6e7df3e2dd5");
}

TEST (CoopParityTests, SettleLogHashVector)
{
  /* One entry of every action type, so the whole canonical encoding is
     locked (pinned in parity_test.ts as well).  */
  const auto log = ParseCanonicalLog (
      "0 move 1 0\n1 move -1 -1\n0 pickup\n1 use health_potion\n"
      "0 equip 5 weapon\n1 unequip 12\n0 wait\n1 gate\n0 gate\n");
  ASSERT_EQ (log.size (), 9u);

  std::string data = "rog-settle-v1\n42\n";
  for (const auto& la : log)
    data += CanonicalActionLine (la.actor, la.action);
  EXPECT_EQ (data,
             "rog-settle-v1\n42\n"
             "0 move 1 0\n1 move -1 -1\n0 pickup\n1 use health_potion\n"
             "0 equip 5 weapon\n1 unequip 12\n0 wait\n1 gate\n0 gate\n");

  EXPECT_EQ (SettleLogHash (42, log), "7ce422e908ecfe7bd587de2740aa91f94a8631ead9bd80f794166b0ad5267297");
  EXPECT_EQ (SettleLogHash (42, {}),
             "892bdea5bc97abd2bc0d0b4991d445aaf42c6d5ee7e68fa572ec5e1ea3d81ffd");
}

/* Join in progress (spec section 12).  The co-op fixture's two players,
   both through the south gate, but participant 1 joins Alice's run in
   progress at JOIN_AT: until then Alice is alone (a round is one action),
   she is standing on the gate mouth when Bob walks in, so he takes the
   late ring scan, and from then on rounds are two actions with Bob after
   Alice.  Then both walk to the north gate (pinned once from a scripted
   BFS policy; the first post-join wait is Alice blocked by Bob).  */
constexpr int JOIN_AT = 6;
const char* const JOIN_FIXTURE_LOG =
  "0 wait;0 wait;0 wait;0 wait;0 wait;0 wait;0 wait;1 move 0 -1;"
  "0 move 0 -1;1 move 0 -1;0 move 0 -1;1 move 0 -1;0 move 0 -1;1 move 0 -1;"
  "0 move 0 -1;1 move 0 -1;0 move 0 -1;1 move 0 -1;0 move 0 -1;1 move 1 -1;"
  "0 move 0 -1;1 move 1 -1;0 move 1 -1;1 move 1 -1;0 move 1 -1;1 move 1 0;"
  "0 move 1 -1;1 move 1 -1;0 move 1 0;1 move 1 -1;0 move 1 -1;1 move 1 -1;"
  "0 move 1 -1;1 move 1 -1;0 move 1 -1;1 move -1 -1;0 move 1 -1;"
  "1 move 1 -1;0 move -1 -1;1 move 0 -1;0 move 1 -1;1 move 0 -1;"
  "0 move 0 -1;1 move 0 -1;0 move 0 -1;1 move 0 -1;0 move 0 -1;1 move 1 -1;"
  "0 move 0 -1;1 move 1 -1;0 move 1 -1;1 move 1 -1;0 move 1 -1;1 move 0 -1;"
  "0 move 1 -1;1 move 0 -1;0 move 0 -1;1 move 1 -1;0 move 0 -1;1 move 1 0;"
  "0 move 1 -1;1 move 1 0;0 move 1 0;1 move 1 0;0 move 1 0;1 move 1 0;"
  "0 move 1 0;1 move 1 0;0 move 1 0;1 move 1 0;0 move 1 0;1 move 1 0;"
  "0 move 1 0;1 move 1 0;0 move 1 0;1 move 1 0;0 move 1 0;1 move 1 0;"
  "0 move 1 0;1 move 1 0;0 move 1 0;1 move 1 -1;0 move 1 0;1 move 0 -1;"
  "0 move 1 -1;1 move 1 -1;0 move 0 -1;1 move 1 -1;0 move 1 -1;1 move 0 -1;"
  "0 move 1 -1;1 move 1 -1;0 move 0 -1;1 move 0 -1;0 move 1 -1;1 move 0 -1;"
  "0 move 0 -1;1 move 0 -1;0 move 0 -1;1 move 0 -1;0 move 0 -1;"
  "1 move -1 -1;0 move 0 -1;1 move -1 0;0 move -1 -1;1 move -1 -1;"
  "0 move -1 0;1 gate;0 move -1 -1;0 gate;";

TEST (CoopParityTests, JoinInProgressVector)
{
  auto setups = CoopFixtureSetups ();
  setups[0].entryDir = "south";
  setups[1].entryDir = "south";
  setups[1].joinAt = JOIN_AT;

  const auto log = ParseCanonicalLog (JOIN_FIXTURE_LOG);
  ASSERT_EQ (log.size (), 110u);

  /* Step through by hand to pin the walk-in itself.  */
  auto game = DungeonGame::CreateMulti (COOP_FIXTURE_SEED, COOP_FIXTURE_DEPTH,
                                         setups);
  std::string spawn;
  for (size_t k = 0; k < log.size (); k++)
    {
      EXPECT_EQ (game.IsPlayerPending (1), static_cast<int> (k) < JOIN_AT);
      ASSERT_TRUE (game.ProcessAction (log[k].actor, log[k].action))
          << "entry " << k;
      if (static_cast<int> (k) + 1 == JOIN_AT)
        {
          char buf[96];
          std::snprintf (buf, sizeof (buf), "p0[%d,%d] p1[%d,%d]",
                         game.GetPlayerX (0), game.GetPlayerY (0),
                         game.GetPlayerX (1), game.GetPlayerY (1));
          spawn = buf;
        }
    }
  ASSERT_TRUE (game.IsGameOver ());

  /* ReplayMulti, which is what the GSP runs, reaches the same place.  */
  auto replay = DungeonGame::ReplayMulti (COOP_FIXTURE_SEED,
                                           COOP_FIXTURE_DEPTH, setups, log);
  ASSERT_EQ (replay.GetMergedLog ().size (), log.size ());
  EXPECT_EQ (replay.GetPlayerX (1), game.GetPlayerX (1));
  EXPECT_EQ (replay.GetPlayerY (1), game.GetPlayerY (1));

  std::vector<int64_t> damages;
  for (int i = 0; i < game.GetPlayerCount (); i++)
    damages.push_back (game.GetDamageDealt (i));
  const auto xpShares = SplitPool (game.GetXpPool (), damages);
  const auto goldShares = SplitPool (game.GetKillGoldPool (), damages);

  std::string line = "PARITY-COOP-JOIN at=" + std::to_string (JOIN_AT)
                   + " spawn " + spawn;
  for (int i = 0; i < game.GetPlayerCount (); i++)
    {
      char buf[256];
      std::snprintf (buf, sizeof (buf),
                     " p%d[survived=%d xp=%lld gold=%lld kills=%d hp=%d"
                     " dmg=%d exit=%s]",
                     i, game.HasPlayerExited (i) ? 1 : 0,
                     static_cast<long long> (xpShares[i]),
                     static_cast<long long> (game.GetTotalGold (i)
                                             + goldShares[i]),
                     game.GetTotalKills (i), game.GetPlayerHp (i),
                     game.GetDamageDealt (i), game.GetExitGate (i).c_str ());
      line += buf;
    }
  line += " turns=" + std::to_string (game.GetTurnCount ());
  line += " hash=" + SettleLogHash (COOP_FIXTURE_VISIT_ID, log);
  std::printf ("%s\n", line.c_str ());

  EXPECT_EQ (line,
             "PARITY-COOP-JOIN at=6 spawn p0[25,38] p1[25,37]"
             " p0[survived=1 xp=0 gold=0 kills=0 hp=74 dmg=0 exit=north]"
             " p1[survived=1 xp=0 gold=0 kills=0 hp=100 dmg=0 exit=north]"
             " turns=110 hash=36e95278c47f137df1c57db9e02dad0f9bee18009f215f886c0d02b092fa0434");
}

/**
 * A pending participant who is marked absent before their join index is
 * cancelled (an abandonment settle from a checkpoint before the walk-in):
 * they never reach the board and the run carries on as Alice's alone.
 */
TEST (CoopParityTests, JoinCancelledBeforeWalkIn)
{
  auto setups = CoopFixtureSetups ();
  setups[1].joinAt = 3;
  auto game = DungeonGame::CreateMulti (COOP_FIXTURE_SEED, COOP_FIXTURE_DEPTH,
                                         setups);
  Action wait;
  wait.type = Action::Type::Wait;
  ASSERT_TRUE (game.ProcessAction (0, wait));
  game.MarkAbsent (1);
  for (int k = 0; k < 5; k++)
    ASSERT_TRUE (game.ProcessAction (0, wait));
  EXPECT_TRUE (game.IsPlayerPending (1));
  EXPECT_FALSE (game.IsPlayerActive (1));
}

} // anonymous namespace
} // namespace rog
