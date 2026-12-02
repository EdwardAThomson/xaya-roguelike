/**
 * Cross-language parity vectors for fog duels (SPEC_psi_fog_duels.md
 * section 10), in the same PARITY-line discipline as
 * duel_parity_tests.cpp: the TypeScript frontend replays the identical
 * pinned inputs and must print these lines byte-for-byte, and the baked
 * expectations guard against a silent drift on this side alone.
 *
 * What is pinned here is everything the GSP's replay computes: symmetric
 * sight, the fog spawn rule, the uncut hidden walk a client derives its
 * PSI input from, and a scripted fog duel that covers a hidden stretch
 * with no contact, non-move actions in hidden rounds, a same-tile
 * resolution, a travel cut at a sub-step later than the first, open rounds
 * and a fight to the death.  The PSI exchange itself is client-only and
 * is pinned in the frontend against PSI_Cpp.
 */

#include "duel_fixture.hpp"

#include "dungeongame.hpp"
#include "hash.hpp"
#include "moveprocessor.hpp"

#include <gtest/gtest.h>

#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace rog
{
namespace
{

constexpr bool FOG = true;

DungeonGame
FogFixtureDuel ()
{
  return DungeonGame::CreateDuel (DUEL_FIXTURE_SEED, DUEL_FIXTURE_DEPTH,
                                  DuelFixtureSetups (),
                                  DUEL_FIXTURE_VISIT_ID, {}, FOG);
}

/** Every tile a player can stand on (floor or gate) that `from` sees,
    in row-major order, as "x,y;" entries.  This is the real part of a
    duellist's PSI sight set for one sub-step.  */
std::string
SightSet (const DungeonGame& game, const int fx, const int fy, int& count)
{
  std::string out;
  count = 0;
  for (int y = 0; y < Dungeon::HEIGHT; y++)
    for (int x = 0; x < Dungeon::WIDTH; x++)
      {
        if (game.GetDungeon ().GetTile (x, y) == Tile::Wall)
          continue;
        if (!game.Sees (fx, fy, x, y))
          continue;
        out += std::to_string (x) + "," + std::to_string (y) + ";";
        count++;
      }
  return out;
}

/* The scripted fog duel.  Both walk in through the south gate and spawn
   out of sight of each other, so round 0 is hidden.

   Rounds 0 to 6 are a hidden stretch with no contact: participant 1
   travels away and back, tries a travel whose first step is a wall (held
   still, like the wait a duel substitutes), and then closes in a tile at
   a time, while participant 0 walks out of the gate mouth, takes off and
   puts back its armour, and commits to a pickup that a clean arena can
   never satisfy.  Round 7 has both step onto the same tile: contact at
   sub-step 1, and participant 1 stays where it was.  Round 8 is open and
   they part again (the travel runs its full length once the opponent is
   out of sight).  Rounds 9 and 10 are hidden; in round 10 participant 1's
   travel is cut at sub-step 2, the moment it comes into view eight tiles
   down the corridor.  From round 11 the duel is open: they close, and
   then trade blows until one dies.  Salts are
   SHA-256("fog-parity:<round>:<participant>") truncated to 32 hex.  */
const std::vector<std::string> FOG_FIXTURE_ROUNDS = {
  "wait,60687f3fc569c4fda2092d00a7fb7f41|travel -1 0,f12b1d66cb9bf34fb75f4c97e68b514a",
  "move 0 -1,cbf94ea7ae62fd01e876dec5d1d35f7c|travel 1 0,ff43e304bd8eefc7cc4c775159cdd5d1",
  "move 0 -1,2ce499d2172472362f68d54f988b65ba|travel 0 -1,224d2faeaea460d967420f128881ff59",
  "move -1 0,b3ee1bbc525dfde00755e87921155526|move 1 0,c90fe47f99e695ef3db249460488a0a6",
  "unequip 2,f0996bd5e03a0ec95f7c02c058c4c55f|move 1 0,17e76c58894d27585e035a0e2ebe841e",
  "pickup,0aefe053113e86edaef064e56ace1e93|move 1 0,ed0459a60823aae1002d76f6606acc00",
  "equip 2 body,3ffa5d632165e934eb9080dfc3b4452e|move 1 0,0404659435ffb238e532a2ff39e82b1f",
  "move 1 -1,ae9696ff44d2ee4ba61c3319e593f5dc|move 1 1,c27eec01a89c4be6eed8319f997f7484",
  "move 0 1,9cfabd878073ce00128f10355d90fa7a|travel -1 0,b722d3f5386084564a43e52196b481cb",
  "travel 0 -1,761c5808467b0d32b1e594f9c26d4415|move -1 0,88891f6034c11634778592537c00a03e",
  "wait,2075da0605ee90c5504bce22d9da4f10|travel 1 0,82521392716138ac78d21435eb4290f2",
  "move -1 0,3d57ff3f910afed944da6cbb4ed5b1db|move 1 0,b051cabf6a83acbb80985072c87615cd",
  "move -1 0,bec7333a289697b5ca0c1994a8e52363|move 1 0,cf1254da6dc119dfd22961a93048ba2b",
  "move -1 0,1b2b51fc3615a8173abc3874775b35dd|move 1 0,e07faaea58bbcf39e72b1b03ab22217d",
  "move -1 0,121778dbe11befbdb9d8dfc49a19d1ac|move 1 0,394a59e4a753eeebf4be5ce6d5ba0459",
  "move -1 0,5688c28d6c649cbc45396e5885502102|move 1 0,2fa98054bc9161989161a7cd6d72b095",
  "move -1 0,69fc76e64caa79d1c5f4ed62a1641186|move 1 0,b954340c74325c18e2afb4a5ab40fd99",
  "move -1 0,d6389b97e250ce71fd2ba5659802def8|move 1 0,96bffabf17b9cc71e836339b669704e6",
  "move -1 0,bce1571a3a476fc8eb58f123eb4bd9ec|move 1 0,7bac687bfb14b63902947ac887661aa5",
  "move -1 0,e403d41ca0574c217b4dd4f76e38579c|move 1 0,1e739ab8992d247706a3f173726deeea",
  "move -1 0,a19e76d2d6a845f4dcd05dcbb42d6be7|move 1 0,0d7b23cc039d9eb52d55bd8e70064e00",
  "move -1 0,e1a495b7d5ead680cfc68683bc480893|move 1 0,bf60644312a1fef9adfa64e5a935c27e",
  "move -1 0,d67aa00191d6e112bb4bef7f46135539|move 1 0,913ddd3284bcfcdcaefb1f7652e1c2f3",
  "move -1 0,aa6c4f42d35d349259981af6d5bd29e7|move 1 0,d675b5648616768d123adbcb095439c1",
  "move -1 0,a226346321e2d268130cd608c02ffe51|move 1 0,e1aabafd7aa07be577a8f972b999e132"
};

/** Hidden rounds before the first contact: the stretch an abandonment
    settle cannot include, because none of it has been opened.  */
constexpr int FOG_FIRST_OPENING_ROUNDS = 8;

/* ************************************************************************** */

TEST (FogParityTests, SeesVector)
{
  const auto game = FogFixtureDuel ();

  const std::vector<std::pair<int, int>> tiles = {
    {56, 38}, {51, 34}, {56, 34}, {42, 3}, {73, 13}, {0, 4},
  };

  std::string line = "PARITY-FOG-SEES";
  std::string all;
  for (const auto& [x, y] : tiles)
    {
      int count = 0;
      const std::string set = SightSet (game, x, y, count);
      all += set + "|";
      line += " " + std::to_string (x) + "," + std::to_string (y) + "="
                + std::to_string (count);
    }
  line += " hash=" + Sha256Hex (all);
  std::printf ("%s\n", line.c_str ());
  EXPECT_EQ (line, 
             "PARITY-FOG-SEES 56,38=8 51,34=17 56,34=24 42,3=34 73,13=42 0,4=13"
             " hash=28b99e5fd2541a8a0fd0e1e1bd1279aa6e828c0479f128b7d25096122d4c1444");
}

TEST (FogParityTests, SeesIsSymmetricAndBounded)
{
  const auto game = FogFixtureDuel ();
  const auto& d = game.GetDungeon ();

  int pairs = 0;
  for (int y1 = 0; y1 < Dungeon::HEIGHT; y1++)
    for (int x1 = 0; x1 < Dungeon::WIDTH; x1++)
      {
        if (d.GetTile (x1, y1) == Tile::Wall)
          continue;
        EXPECT_TRUE (game.Sees (x1, y1, x1, y1));
        for (int y2 = 0; y2 < Dungeon::HEIGHT; y2++)
          for (int x2 = 0; x2 < Dungeon::WIDTH; x2++)
            {
              if (d.GetTile (x2, y2) == Tile::Wall)
                continue;
              const bool s = game.Sees (x1, y1, x2, y2);
              ASSERT_EQ (s, game.Sees (x2, y2, x1, y1))
                  << x1 << "," << y1 << " vs " << x2 << "," << y2;
              const int dx = x2 - x1;
              const int dy = y2 - y1;
              if (dx * dx + dy * dy > 64)
                ASSERT_FALSE (s);
              /* Adjacent tiles always see each other: the fact the
                 hidden-round rules lean on.  */
              if (dx >= -1 && dx <= 1 && dy >= -1 && dy <= 1)
                ASSERT_TRUE (s);
              if (s)
                pairs++;
            }
      }
  EXPECT_GT (pairs, 0);
}

TEST (FogParityTests, CleanArenaAndHiddenStart)
{
  const auto game = FogFixtureDuel ();
  EXPECT_TRUE (game.IsFog ());
  EXPECT_EQ (game.GetMonsterCount (), 0);
  EXPECT_TRUE (game.GetGroundItems ().empty ());
  EXPECT_TRUE (game.IsRoundHidden ());

  /* The same duel without the flag is exactly the 4a one.  */
  const auto open = DungeonGame::CreateDuel (
      DUEL_FIXTURE_SEED, DUEL_FIXTURE_DEPTH, DuelFixtureSetups (),
      DUEL_FIXTURE_VISIT_ID);
  EXPECT_FALSE (open.IsFog ());
  EXPECT_FALSE (open.IsRoundHidden ());
  EXPECT_EQ (open.GetMonsterCount (), 13);
}

/**
 * The fog spawn rule: participant 1 is the first tile of the plain
 * spacing walk, at least DUEL_SPAWN_SPACING steps in, that participant 0
 * does not see.  Checked as a property over many dungeons, and pinned on
 * two: the fixture, where the plain tile already qualifies, and the first
 * seed found where it does not and the walk has to carry on.
 */
TEST (FogParityTests, SpawnVector)
{
  auto setups = DuelFixtureSetups ();

  int differ = 0;
  std::string firstDiffer;
  for (int n = 0; n < 200; n++)
    {
      const std::string seed = "fog-spawn-" + std::to_string (n);
      for (const char* dir : {"north", "south", "east", "west"})
        {
          setups[0].entryDir = dir;
          setups[1].entryDir = dir;
          const auto plain = DungeonGame::CreateDuel (seed, 3, setups, 1);
          const auto fog = DungeonGame::CreateDuel (seed, 3, setups, 1, {},
                                                     FOG);
          ASSERT_EQ (fog.GetPlayerX (0), plain.GetPlayerX (0));
          ASSERT_EQ (fog.GetPlayerY (0), plain.GetPlayerY (0));

          const bool plainSeen = plain.Sees (
              plain.GetPlayerX (0), plain.GetPlayerY (0),
              plain.GetPlayerX (1), plain.GetPlayerY (1));
          const bool moved = fog.GetPlayerX (1) != plain.GetPlayerX (1)
                               || fog.GetPlayerY (1) != plain.GetPlayerY (1);
          /* The rule only ever moves a spawn that was in sight.  */
          ASSERT_EQ (moved && !plainSeen, false) << seed << " " << dir;
          if (moved)
            {
              ASSERT_TRUE (fog.IsRoundHidden ()) << seed << " " << dir;
              differ++;
              if (firstDiffer.empty ())
                firstDiffer = seed + ":" + dir;
            }
          else if (!plainSeen)
            ASSERT_TRUE (fog.IsRoundHidden ()) << seed << " " << dir;
        }
    }
  EXPECT_GT (differ, 0) << "no seed exercised the out-of-sight walk";

  const auto fixture = FogFixtureDuel ();
  setups[0].entryDir = "east";
  setups[1].entryDir = "east";
  const auto walked = DungeonGame::CreateDuel ("fog-spawn-0", 3, setups, 1, {},
                                                FOG);
  const auto plain = DungeonGame::CreateDuel ("fog-spawn-0", 3, setups, 1);

  char buf[256];
  std::snprintf (buf, sizeof (buf),
                 "PARITY-FOG-SPAWN fixture p0[%d,%d] p1[%d,%d] hidden=%d"
                 " walked p0[%d,%d] plain1[%d,%d] p1[%d,%d] hidden=%d",
                 fixture.GetPlayerX (0), fixture.GetPlayerY (0),
                 fixture.GetPlayerX (1), fixture.GetPlayerY (1),
                 fixture.IsRoundHidden () ? 1 : 0,
                 walked.GetPlayerX (0), walked.GetPlayerY (0),
                 plain.GetPlayerX (1), plain.GetPlayerY (1),
                 walked.GetPlayerX (1), walked.GetPlayerY (1),
                 walked.IsRoundHidden () ? 1 : 0);
  std::printf ("%s (first differing: %s, %d of 800)\n", buf,
               firstDiffer.c_str (), differ);
  EXPECT_EQ (std::string (buf), 
             "PARITY-FOG-SPAWN fixture p0[56,38] p1[51,34] hidden=1 walked"
             " p0[78,2] plain1[78,10] p1[78,11] hidden=1");
}

/** The uncut walk a client builds its PSI position set from.  */
TEST (FogParityTests, HiddenWalkVector)
{
  const auto game = FogFixtureDuel ();

  const std::vector<std::pair<int, std::string>> cases = {
    {1, "travel -1 0"},   /* a full eight tiles down the corridor */
    {1, "travel 0 -1"},   /* first step is a wall: holds still */
    {0, "travel 0 -1"},   /* stops at the corridor's far wall */
    {0, "move 0 -1"},     /* one tile, then holds */
    {0, "wait"},
    {1, "travel 1 1"},
  };

  std::string line = "PARITY-FOG-WALK";
  for (const auto& [actor, body] : cases)
    {
      const auto walk = game.HiddenWalk (actor, ParseActionBody (body));
      ASSERT_EQ (walk.size (), 8u);
      line += " " + std::to_string (actor) + ":";
      for (size_t k = 0; k < walk.size (); k++)
        line += (k == 0 ? "" : "/") + std::to_string (walk[k].first) + ","
                  + std::to_string (walk[k].second);
    }
  std::printf ("%s\n", line.c_str ());
  EXPECT_EQ (line, 
             "PARITY-FOG-WALK 1:50,34/49,34/48,34/47,34/46,34/45,34/44,34/43,34"
             " 1:51,34/51,34/51,34/51,34/51,34/51,34/51,34/51,34"
             " 0:56,37/56,36/56,35/56,34/56,34/56,34/56,34/56,34"
             " 0:56,37/56,37/56,37/56,37/56,37/56,37/56,37/56,37"
             " 0:56,38/56,38/56,38/56,38/56,38/56,38/56,38/56,38"
             " 1:51,34/51,34/51,34/51,34/51,34/51,34/51,34/51,34");
}

TEST (FogParityTests, FoughtOutFogDuelVector)
{
  const auto rounds = ParseRounds (FOG_FIXTURE_ROUNDS);
  auto game = FogFixtureDuel ();

  std::vector<LoggedAction> log;
  std::string trace;
  int hidden = 0;
  for (const auto& round : rounds)
    {
      if (game.IsGameOver ())
        break;
      const bool wasHidden = game.IsRoundHidden ();
      const int t = game.GetRoundIndex ();
      const size_t before = log.size ();
      DriveDuel (game, DUEL_FIXTURE_VISIT_ID, {round}, log);

      /* A hidden round draws nothing (spec section 3b): the stream after
         its actions is the one the round's reseed left.  */
      if (wasHidden)
        {
          hidden++;
          auto probe = DungeonGame::ReplayDuel (
              DUEL_FIXTURE_SEED, DUEL_FIXTURE_DEPTH, DuelFixtureSetups (),
              DUEL_FIXTURE_VISIT_ID,
              std::vector<LoggedAction> (log.begin (), log.end () - 2), {},
              FOG);
          ASSERT_EQ (probe.GetMergedLog ().size (), log.size () - 2);
          EXPECT_EQ (probe.SerializeRng (), game.SerializeRng ())
              << "hidden round " << t << " drew from the RNG";
        }
      ASSERT_GT (log.size (), before);

      trace += std::to_string (t) + (wasHidden ? "h" : "o") + ":"
                 + std::to_string (game.GetPlayerX (0)) + ","
                 + std::to_string (game.GetPlayerY (0)) + ":"
                 + std::to_string (game.GetPlayerX (1)) + ","
                 + std::to_string (game.GetPlayerY (1)) + ";";

      /* The pinned moments, asserted directly so a break reports itself
         here and not as a hash difference.  */
      if (t == 6)
        {
          EXPECT_TRUE (game.IsRoundHidden ());
          EXPECT_EQ (game.GetPlayerX (0), 55);
          EXPECT_EQ (game.GetPlayerY (0), 36);
          EXPECT_EQ (game.GetPlayerX (1), 55);
          EXPECT_EQ (game.GetPlayerY (1), 34);
        }
      if (t == 7)
        {
          /* Both stepped onto (56,35): participant 1 stays put.  */
          EXPECT_EQ (game.GetPlayerX (0), 56);
          EXPECT_EQ (game.GetPlayerY (0), 35);
          EXPECT_EQ (game.GetPlayerX (1), 55);
          EXPECT_EQ (game.GetPlayerY (1), 34);
          EXPECT_FALSE (game.IsRoundHidden ());
        }
      if (t == 8)
        {
          /* Open round: the travel ran all eight tiles once out of view.  */
          EXPECT_EQ (game.GetPlayerX (1), 47);
          EXPECT_TRUE (game.IsRoundHidden ());
        }
      if (t == 10)
        {
          /* Travel cut at sub-step 2, eight tiles from the opponent.  */
          EXPECT_EQ (game.GetPlayerX (0), 56);
          EXPECT_EQ (game.GetPlayerX (1), 48);
          EXPECT_EQ (game.GetPlayerY (1), 34);
          EXPECT_FALSE (game.IsRoundHidden ());
        }
    }

  ASSERT_TRUE (game.IsGameOver ());
  ASSERT_EQ (game.GetMergedLog ().size (), log.size ());

  /* The settlement path replays the log alone.  */
  auto replay = DungeonGame::ReplayDuel (DUEL_FIXTURE_SEED,
                                          DUEL_FIXTURE_DEPTH,
                                          DuelFixtureSetups (),
                                          DUEL_FIXTURE_VISIT_ID, log, {},
                                          FOG);
  ASSERT_EQ (replay.GetMergedLog ().size (), log.size ());
  EXPECT_EQ (replay.GetPlayerX (0), game.GetPlayerX (0));
  EXPECT_EQ (replay.GetPlayerX (1), game.GetPlayerX (1));

  std::string line = DuelParityLine ("PARITY-FOG", game, log);
  line += " hidden=" + std::to_string (hidden);
  line += " trace=" + Sha256Hex (trace);
  std::printf ("%s\n", line.c_str ());

  std::string replayLine = DuelParityLine ("PARITY-FOG", replay, log);
  EXPECT_EQ (line.substr (0, replayLine.size ()), replayLine);

  EXPECT_EQ (line, 
             "PARITY-FOG p0[dead=0 exited=0 absent=0 xp=0 gold=0 kills=0 hp=39"
             " dmg=0 pvp=95 death=0 exit=] p1[dead=1 exited=0 absent=0 xp=0"
             " gold=0 kills=0 hp=0 dmg=0 pvp=61 death=1 exit=] winner=0"
             " rounds=24 entries=149"
             " hash=72ac71d606ab34d4dcd7dfe1300a2fa88ce1411099fcf4574177ba70a554eff4"
             " hidden=10"
             " trace=b87750aa98f67964f1e1f98fd6f69d3501b351ca9dff6caf1f5b1d59067224aa");
}

/**
 * An abandonment settle during a hidden stretch.  The settled prefix ends
 * at the last opening (spec section 7): the hidden rounds since are in
 * nobody's log, and the absent duellist is the loser.
 */
TEST (FogParityTests, AbandonedInAHiddenStretchVector)
{
  const auto rounds = ParseRounds (FOG_FIXTURE_ROUNDS);
  /* Up to and including round 8, the open round after the first contact:
     everything revealed so far.  Rounds 9 on are hidden again.  */
  const std::vector<Round> prefix (
      rounds.begin (), rounds.begin () + FOG_FIRST_OPENING_ROUNDS + 1);

  auto game = FogFixtureDuel ();
  std::vector<LoggedAction> log;
  DriveDuel (game, DUEL_FIXTURE_VISIT_ID, prefix, log);

  ASSERT_FALSE (game.IsGameOver ());
  ASSERT_TRUE (game.IsRoundHidden ());
  ASSERT_EQ (game.GetPhase (), DungeonGame::Phase::Commit);

  game.MarkAbsent (1);
  EXPECT_TRUE (game.IsGameOver ());
  EXPECT_EQ (game.GetDuelWinner (), 0);

  const std::string line = DuelParityLine ("PARITY-FOG-ABANDON", game, log);
  std::printf ("%s\n", line.c_str ());
  EXPECT_EQ (line, 
             "PARITY-FOG-ABANDON p0[dead=0 exited=0 absent=0 xp=0 gold=0 kills=0"
             " hp=100 dmg=0 pvp=0 death=0 exit=] p1[dead=0 exited=0 absent=1"
             " xp=0 gold=0 kills=0 hp=95 dmg=0 pvp=0 death=0 exit=] winner=0"
             " rounds=9 entries=54"
             " hash=9d0653acd10f39ed973990fe51d7636853337926bb318d4367518fd08bc36185");
}

/* ************************************************************************** */

/** Plays one round with the given bodies and fresh fixed salts.  */
void
PlayRound (DungeonGame& game, const std::string& a, const std::string& b,
           std::vector<LoggedAction>& log)
{
  const std::string t = std::to_string (game.GetRoundIndex ());
  Round round;
  round.push_back ({ParseActionBody (a),
                    Sha256Hex ("fog-test:" + t + ":0").substr (0, 32)});
  round.push_back ({ParseActionBody (b),
                    Sha256Hex ("fog-test:" + t + ":1").substr (0, 32)});
  DriveDuel (game, DUEL_FIXTURE_VISIT_ID, {round}, log);
}

TEST (FogDuelTests, ConcessionInAHiddenRoundEndsItBeforeAnyStep)
{
  auto game = FogFixtureDuel ();
  std::vector<LoggedAction> log;

  /* Participant 0 steps back onto the gate it came in by.  */
  PlayRound (game, "move 0 1", "wait", log);
  ASSERT_TRUE (game.IsRoundHidden ());
  ASSERT_EQ (game.GetPlayerY (0), 39);

  /* It concedes while participant 1 has committed to a travel.  Canonical
     order ends the duel at the concession, as in 4a, so participant 1's
     action is never applied or logged.  */
  PlayRound (game, "gate", "travel -1 0", log);
  EXPECT_TRUE (game.IsGameOver ());
  EXPECT_EQ (game.GetDuelWinner (), 1);
  EXPECT_EQ (game.GetPlayerX (1), 51);
  EXPECT_EQ (game.GetPlayerY (1), 34);
}

TEST (FogDuelTests, LaterConcessionCancelsAHeldBackWalk)
{
  /* Participant 0 comes in from the north and never sees the south end;
     participant 1 walks back to the south gate it came in by.  */
  auto setups = DuelFixtureSetups ();
  setups[0].entryDir = "north";
  setups[1].entryDir = "south";
  auto game = DungeonGame::CreateDuel (DUEL_FIXTURE_SEED, DUEL_FIXTURE_DEPTH,
                                        setups, DUEL_FIXTURE_VISIT_ID, {},
                                        FOG);
  ASSERT_TRUE (game.IsRoundHidden ());
  ASSERT_EQ (game.GetPlayerX (1), 51);
  ASSERT_EQ (game.GetPlayerY (1), 34);
  const int x0 = game.GetPlayerX (0);
  const int y0 = game.GetPlayerY (0);

  std::vector<LoggedAction> log;
  for (int k = 0; k < 5; k++)
    PlayRound (game, "wait", "move 1 0", log);
  for (int k = 0; k < 5; k++)
    PlayRound (game, "wait", "move 0 1", log);
  ASSERT_TRUE (game.IsRoundHidden ());
  ASSERT_EQ (game.GetDungeon ().GetTile (game.GetPlayerX (1),
                                          game.GetPlayerY (1)),
             Tile::Gate);

  /* Participant 0 commits to a travel, participant 1 concedes: the gate
     exit takes effect before sub-step 1, so the travel never happens.  */
  PlayRound (game, "travel 0 1", "gate", log);
  EXPECT_TRUE (game.IsGameOver ());
  EXPECT_EQ (game.GetDuelWinner (), 0);
  EXPECT_EQ (game.GetPlayerX (0), x0);
  EXPECT_EQ (game.GetPlayerY (0), y0);
}

TEST (FogDuelTests, AFogLogDoesNotReplayAsAnOpenDuel)
{
  /* The same entries mean different things with and without the flag,
     which is why the flag lives on the visit row and not in the log.  */
  const auto rounds = ParseRounds (FOG_FIXTURE_ROUNDS);
  auto game = FogFixtureDuel ();
  std::vector<LoggedAction> log;
  DriveDuel (game, DUEL_FIXTURE_VISIT_ID, rounds, log);
  ASSERT_TRUE (game.IsGameOver ());

  /* Walk both through the log side by side.  This fixture happens to end
     in the same place either way (since the bump is judged at round open,
     the closing fight resolves identically), so compare the board as it
     goes rather than only the outcome: the fog spawn and the hidden
     rounds put the duellists somewhere else along the way.  */
  auto fogged = FogFixtureDuel ();
  auto open = DungeonGame::CreateDuel (
      DUEL_FIXTURE_SEED, DUEL_FIXTURE_DEPTH, DuelFixtureSetups (),
      DUEL_FIXTURE_VISIT_ID);
  bool differed = false;
  for (const auto& la : log)
    {
      const bool a = fogged.ProcessAction (la.actor, la.action);
      const bool b = open.ProcessAction (la.actor, la.action);
      if (a != b)
        {
          differed = true;
          break;
        }
      for (int i = 0; i < 2; i++)
        if (fogged.GetPlayerX (i) != open.GetPlayerX (i)
              || fogged.GetPlayerY (i) != open.GetPlayerY (i)
              || fogged.GetPlayerHp (i) != open.GetPlayerHp (i))
          differed = true;
    }
  EXPECT_TRUE (differed);
}

} // anonymous namespace
} // namespace rog
