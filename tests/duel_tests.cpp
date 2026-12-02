/**
 * Behavioural tests for duels (SPEC_multiplayer_pvp.md): the round
 * protocol the engine enforces, the stake escrow on the move layer, and
 * the settlement that pays the pot out.  The cross-language vectors live
 * in duel_parity_tests.cpp; these are the rules that do not need to be
 * byte-identical with the frontend, only correct.
 */

#include "moveprocessor.hpp"
#include "statejson.hpp"
#include "testutils.hpp"

#include "dungeongame.hpp"
#include "hash.hpp"
#include "items.hpp"

#include <glog/logging.h>
#include <gtest/gtest.h>

#include <json/json.h>

#include <string>
#include <vector>

namespace rog
{
namespace
{

Action
MoveAction (const int dx, const int dy)
{
  Action a;
  a.type = Action::Type::Move;
  a.dx = dx;
  a.dy = dy;
  return a;
}

Action
WaitAction ()
{
  Action a;
  a.type = Action::Type::Wait;
  return a;
}

Action
CommitAction (const std::string& hex)
{
  Action a;
  a.type = Action::Type::Commit;
  a.hex = hex;
  return a;
}

Action
RevealAction (const std::string& hex)
{
  Action a;
  a.type = Action::Type::Reveal;
  a.hex = hex;
  return a;
}

std::vector<DungeonGame::PlayerSetup>
TwoSetups (const std::string& entryDir = "south")
{
  DungeonGame::PlayerSetup a;
  a.stats.level = 3;
  a.stats.strength = 13;
  a.stats.dexterity = 11;
  a.stats.constitution = 10;
  a.stats.intelligence = 10;
  a.stats.equipAttack = 5;
  a.stats.equipDefense = 2;
  a.hp = 100;
  a.maxHp = 100;
  a.potions = {{"health_potion", 1}};
  a.entryDir = entryDir;

  DungeonGame::PlayerSetup b = a;
  b.stats.level = 2;
  b.stats.strength = 12;
  b.stats.dexterity = 9;
  b.hp = 95;
  b.maxHp = 105;
  b.entryDir = entryDir;

  return {a, b};
}

constexpr int64_t VISIT = 11;
constexpr const char* SEED = "duel-parity-1";
constexpr int DEPTH = 3;

/** Salt k, as a valid 16-byte hex string.  */
std::string
Salt (const int k)
{
  return Sha256Hex ("duel-test-" + std::to_string (k)).substr (0, 32);
}

/** Drives one full round in which both participants do `a0` and `a1`.  */
void
PlayRound (DungeonGame& game, const Action& a0, const Action& a1,
           const int saltBase)
{
  const int t = game.GetRoundIndex ();
  const Action acts[2] = {a0, a1};
  for (int i = 0; i < 2; i++)
    ASSERT_TRUE (game.ProcessAction (i, CommitAction (
        DuelCommitHash (VISIT, t, i, acts[i], Salt (saltBase + i)))));
  for (int i = 0; i < 2; i++)
    ASSERT_TRUE (game.ProcessAction (i, RevealAction (Salt (saltBase + i))));
  for (int i = 0; i < 2; i++)
    {
      if (game.IsGameOver () || !game.IsPlayerActive (i))
        continue;
      ASSERT_TRUE (game.ProcessAction (i, acts[i]));
    }
}

/**
 * Duellists who walk in through the same gate start DUEL_SPAWN_SPACING
 * steps apart (pvp spec section 2d): on this fixture participant 0 is on
 * the south gate mouth (56, 38) and participant 1 eight steps in at
 * (51, 34).  Walks them into contact over six rounds, leaving participant 1
 * directly above participant 0 at (56, 36) / (56, 37), which is where the
 * tests of bumping and of the round's entropy want them.
 */
void
Converge (DungeonGame& game, const int saltBase)
{
  ASSERT_EQ (game.GetPlayerX (0), 56);
  ASSERT_EQ (game.GetPlayerY (0), 38);
  ASSERT_EQ (game.GetPlayerX (1), 51);
  ASSERT_EQ (game.GetPlayerY (1), 34);

  for (int k = 0; k < 4; k++)
    PlayRound (game, WaitAction (), MoveAction (1, 0), saltBase + 2 * k);
  PlayRound (game, WaitAction (), MoveAction (1, 1), saltBase + 8);
  PlayRound (game, MoveAction (0, -1), MoveAction (0, 1), saltBase + 10);

  ASSERT_EQ (game.GetPlayerX (0), 56);
  ASSERT_EQ (game.GetPlayerY (0), 37);
  ASSERT_EQ (game.GetPlayerX (1), 56);
  ASSERT_EQ (game.GetPlayerY (1), 36);
}

/* ************************************************************************ */

class DuelEngineTests : public testing::Test
{
};

TEST_F (DuelEngineTests, CoopNeverAcceptsCommitOrReveal)
{
  auto game = DungeonGame::CreateMulti (SEED, DEPTH, TwoSetups ());
  EXPECT_FALSE (game.IsDuel ());
  EXPECT_EQ (game.GetPhase (), DungeonGame::Phase::Act);

  EXPECT_FALSE (game.ProcessAction (0, CommitAction (std::string (64, 'a'))));
  EXPECT_FALSE (game.ProcessAction (0, RevealAction (std::string (32, 'b'))));

  /* A plain co-op action still works, and nothing was logged by the two
     rejected protocol entries.  */
  EXPECT_TRUE (game.ProcessAction (0, WaitAction ()));
  EXPECT_EQ (game.GetMergedLog ().size (), 1u);
}

TEST_F (DuelEngineTests, RoundStepsAreOrdered)
{
  auto game = DungeonGame::CreateDuel (SEED, DEPTH, TwoSetups (), VISIT);
  ASSERT_TRUE (game.IsDuel ());
  ASSERT_EQ (game.GetPhase (), DungeonGame::Phase::Commit);

  const Action act = WaitAction ();
  const std::string h0 = DuelCommitHash (VISIT, 0, 0, act, Salt (0));

  /* An action, or a reveal, before the commits are in: refused.  */
  EXPECT_FALSE (game.ProcessAction (0, act));
  EXPECT_FALSE (game.ProcessAction (0, RevealAction (Salt (0))));

  /* Out of turn: participant 1 may not commit before participant 0.  */
  EXPECT_FALSE (game.ProcessAction (1, CommitAction (h0)));

  ASSERT_TRUE (game.ProcessAction (0, CommitAction (h0)));
  EXPECT_EQ (game.GetPhase (), DungeonGame::Phase::Commit);
  ASSERT_TRUE (game.ProcessAction (1, CommitAction (
      DuelCommitHash (VISIT, 0, 1, act, Salt (1)))));
  EXPECT_EQ (game.GetPhase (), DungeonGame::Phase::Reveal);

  /* Now a commit is what is out of place.  */
  EXPECT_FALSE (game.ProcessAction (0, CommitAction (h0)));
  ASSERT_TRUE (game.ProcessAction (0, RevealAction (Salt (0))));
  ASSERT_TRUE (game.ProcessAction (1, RevealAction (Salt (1))));
  EXPECT_EQ (game.GetPhase (), DungeonGame::Phase::Act);

  ASSERT_TRUE (game.ProcessAction (0, act));
  ASSERT_TRUE (game.ProcessAction (1, act));

  /* Round closed: back to committing, one round further on.  */
  EXPECT_EQ (game.GetPhase (), DungeonGame::Phase::Commit);
  EXPECT_EQ (game.GetRoundIndex (), 1);
}

TEST_F (DuelEngineTests, MalformedCommitAndRevealRejected)
{
  auto game = DungeonGame::CreateDuel (SEED, DEPTH, TwoSetups (), VISIT);

  EXPECT_FALSE (game.ProcessAction (0, CommitAction ("")));
  EXPECT_FALSE (game.ProcessAction (0, CommitAction (std::string (63, 'a'))));
  EXPECT_FALSE (game.ProcessAction (0, CommitAction (std::string (64, 'A'))));
  EXPECT_FALSE (game.ProcessAction (0, CommitAction (std::string (64, 'z'))));

  const Action act = WaitAction ();
  ASSERT_TRUE (game.ProcessAction (0, CommitAction (
      DuelCommitHash (VISIT, 0, 0, act, Salt (0)))));
  ASSERT_TRUE (game.ProcessAction (1, CommitAction (
      DuelCommitHash (VISIT, 0, 1, act, Salt (1)))));

  /* A salt has to be 16 bytes of lowercase hex.  */
  EXPECT_FALSE (game.ProcessAction (0, RevealAction (std::string (31, 'b'))));
  EXPECT_FALSE (game.ProcessAction (0, RevealAction (std::string (32, 'X'))));
  EXPECT_TRUE (game.ProcessAction (0, RevealAction (Salt (0))));
}

TEST_F (DuelEngineTests, RevealMustOpenTheCommitment)
{
  auto game = DungeonGame::CreateDuel (SEED, DEPTH, TwoSetups (), VISIT);
  const Action act = WaitAction ();

  ASSERT_TRUE (game.ProcessAction (0, CommitAction (
      DuelCommitHash (VISIT, 0, 0, act, Salt (0)))));
  ASSERT_TRUE (game.ProcessAction (1, CommitAction (
      DuelCommitHash (VISIT, 0, 1, act, Salt (1)))));

  /* Participant 0 reveals a DIFFERENT salt from the one it committed
     with.  The reveal itself is well-formed, so it is accepted; the
     action that follows is what fails to open the commitment.  */
  ASSERT_TRUE (game.ProcessAction (0, RevealAction (Salt (99))));
  ASSERT_TRUE (game.ProcessAction (1, RevealAction (Salt (1))));
  EXPECT_FALSE (game.ProcessAction (0, act));
}

TEST_F (DuelEngineTests, ActionMustMatchTheCommitment)
{
  auto game = DungeonGame::CreateDuel (SEED, DEPTH, TwoSetups (), VISIT);
  const Action committed = WaitAction ();

  ASSERT_TRUE (game.ProcessAction (0, CommitAction (
      DuelCommitHash (VISIT, 0, 0, committed, Salt (0)))));
  ASSERT_TRUE (game.ProcessAction (1, CommitAction (
      DuelCommitHash (VISIT, 0, 1, committed, Salt (1)))));
  ASSERT_TRUE (game.ProcessAction (0, RevealAction (Salt (0))));
  ASSERT_TRUE (game.ProcessAction (1, RevealAction (Salt (1))));

  /* Committed to a wait, then tried to move: the replay fails.  This is
     the whole point of the commitment -- the choice is sealed before the
     round's entropy is known.  */
  EXPECT_FALSE (game.ProcessAction (0, MoveAction (0, -1)));
  EXPECT_TRUE (game.ProcessAction (0, committed));
}

TEST_F (DuelEngineTests, CommitmentIsBoundToVisitAndRound)
{
  const Action act = WaitAction ();
  auto game = DungeonGame::CreateDuel (SEED, DEPTH, TwoSetups (), VISIT);

  /* A commitment made for a different visit, or a different round, does
     not open here, so it can never be replayed across either.  */
  ASSERT_TRUE (game.ProcessAction (0, CommitAction (
      DuelCommitHash (VISIT + 1, 0, 0, act, Salt (0)))));
  ASSERT_TRUE (game.ProcessAction (1, CommitAction (
      DuelCommitHash (VISIT, 1, 1, act, Salt (1)))));
  ASSERT_TRUE (game.ProcessAction (0, RevealAction (Salt (0))));
  ASSERT_TRUE (game.ProcessAction (1, RevealAction (Salt (1))));
  EXPECT_FALSE (game.ProcessAction (0, act));

  EXPECT_NE (DuelCommitHash (VISIT, 0, 0, act, Salt (0)),
             DuelCommitHash (VISIT, 0, 1, act, Salt (0)));
}

TEST_F (DuelEngineTests, OvertakenActionBecomesAWait)
{
  auto game = DungeonGame::CreateDuel (SEED, DEPTH, TwoSetups (), VISIT);

  /* Participant 0 spawns at (56, 38), participant 1 eight steps in;
     stepping DOWN lands on the gate tile, stepping further down leaves
     the grid.  Committing to that impossible move is applied as a wait
     while the log keeps the action the commitment covers.  */
  const int x0 = game.GetPlayerX (0), y0 = game.GetPlayerY (0);
  const Action offGrid = MoveAction (0, 1);
  const Action wait = WaitAction ();

  /* Walk participant 0 onto the bottom row first.  */
  PlayRound (game, MoveAction (0, 1), wait, 0);
  ASSERT_EQ (game.GetPlayerY (0), y0 + 1);
  ASSERT_EQ (game.GetPlayerX (0), x0);
  ASSERT_EQ (game.GetPlayerY (0), Dungeon::HEIGHT - 1);

  const int before = game.GetMergedLog ().size ();
  PlayRound (game, offGrid, wait, 10);

  /* It did not move, and the entry in the log is the committed move, not
     a substituted wait -- otherwise the commitment would stop opening.  */
  EXPECT_EQ (game.GetPlayerY (0), Dungeon::HEIGHT - 1);
  ASSERT_EQ (game.GetMergedLog ().size (), before + 6u);
  const auto& entry = game.GetMergedLog ()[before + 4];
  EXPECT_EQ (entry.actor, 0);
  EXPECT_EQ (entry.action.type, Action::Type::Move);
  EXPECT_EQ (entry.action.dy, 1);

  /* And the round still closed normally.  */
  EXPECT_EQ (game.GetPhase (), DungeonGame::Phase::Commit);
  EXPECT_EQ (game.GetRoundIndex (), 2);
}

TEST_F (DuelEngineTests, BumpingAHostileParticipantAttacks)
{
  auto game = DungeonGame::CreateDuel (SEED, DEPTH, TwoSetups (), VISIT);
  Converge (game, 1000);
  const int hpBefore = game.GetPlayerHp (1);

  /* Participant 1 is directly above participant 0.  */
  ASSERT_EQ (game.GetPlayerX (0), game.GetPlayerX (1));
  ASSERT_EQ (game.GetPlayerY (0), game.GetPlayerY (1) + 1);

  PlayRound (game, MoveAction (0, -1), WaitAction (), 0);

  /* Attacking does not move the attacker, and the damage is tracked apart
     from the monster-damage pools.  */
  EXPECT_EQ (game.GetPlayerY (0), game.GetPlayerY (1) + 1);
  EXPECT_LT (game.GetPlayerHp (1), hpBefore);
  EXPECT_GT (game.GetPvpDamage (0), 0);
  EXPECT_EQ (game.GetDamageDealt (0), 0);
  EXPECT_EQ (game.GetXpPool (), 0);
}

TEST_F (DuelEngineTests, BumpIsJudgedAtRoundOpen)
{
  /* ENGINE_BATCH item 17.  Participant 0 steps back off its tile while
     participant 1, later in canonical order, bumps that same tile.  Both
     chose against the board as the round opened, when 0 stood there, so
     it is an attack -- exactly what it would have been had 1 acted first
     -- and 1 does not walk into the tile 0 vacated.  */
  auto game = DungeonGame::CreateDuel (SEED, DEPTH, TwoSetups (), VISIT);
  Converge (game, 1000);
  ASSERT_EQ (game.GetPlayerY (0), 37);
  ASSERT_EQ (game.GetPlayerY (1), 36);

  PlayRound (game, MoveAction (0, 1), MoveAction (0, 1), 40);

  EXPECT_EQ (game.GetPlayerY (0), 38);
  EXPECT_EQ (game.GetPlayerY (1), 36);
  EXPECT_EQ (game.GetPvpDamage (1) > 0, game.GetPlayerHp (0) < 100);
}

TEST_F (DuelEngineTests, TileTakenThisRoundIsNotABump)
{
  /* The other way round: a tile that was EMPTY when the round opened is
     no bump, even once the opponent has stepped onto it earlier in the
     round.  It is simply occupied, so the later move is played as a wait
     and nobody is hit.  */
  auto game = DungeonGame::CreateDuel (SEED, DEPTH, TwoSetups (), VISIT);
  Converge (game, 2000);
  ASSERT_NE (game.GetDungeon ().GetTile (55, 36), Tile::Wall);
  const int hp0 = game.GetPlayerHp (0);

  /* 0 at (56, 37) steps up-left to (55, 36); 1 at (56, 36) steps left
     onto the same tile.  */
  PlayRound (game, MoveAction (-1, -1), MoveAction (-1, 0), 60);

  EXPECT_EQ (game.GetPlayerX (0), 55);
  EXPECT_EQ (game.GetPlayerY (0), 36);
  EXPECT_EQ (game.GetPlayerX (1), 56);
  EXPECT_EQ (game.GetPlayerY (1), 36);
  EXPECT_EQ (game.GetPvpDamage (1), 0);
  EXPECT_EQ (game.GetPlayerHp (0), hp0);
}

TEST_F (DuelEngineTests, CoopSwapsInsteadOfAttacking)
{
  auto game = DungeonGame::CreateMulti (SEED, DEPTH, TwoSetups ());
  const int hpBefore = game.GetPlayerHp (1);
  const int x1 = game.GetPlayerX (1), y1 = game.GetPlayerY (1);

  /* The same bump in a co-op run never hurts: it swaps the two allies
     (ENGINE_BATCH item 16).  */
  EXPECT_TRUE (game.ProcessAction (0, MoveAction (0, -1)));
  EXPECT_EQ (game.GetPlayerHp (1), hpBefore);
  EXPECT_EQ (game.GetPlayerX (0), x1);
  EXPECT_EQ (game.GetPlayerY (0), y1);
}

TEST_F (DuelEngineTests, SaltsDecideTheRoundsEntropy)
{
  /* Same seed, same actions, different salts: different rolls.  Neither
     player can predict the round when choosing, because the other salt is
     committed but unrevealed.  */
  auto a = DungeonGame::CreateDuel (SEED, DEPTH, TwoSetups (), VISIT);
  auto b = DungeonGame::CreateDuel (SEED, DEPTH, TwoSetups (), VISIT);
  Converge (a, 1000);
  Converge (b, 1000);

  for (int r = 0; r < 6; r++)
    {
      PlayRound (a, MoveAction (0, -1), MoveAction (0, 1), r * 2);
      PlayRound (b, MoveAction (0, -1), MoveAction (0, 1), 500 + r * 2);
    }

  EXPECT_NE (a.GetPvpDamage (0), b.GetPvpDamage (0));
}

/** Walking steps (8-connected over floor) from (ax, ay) to every tile.  */
std::vector<int>
WalkDistances (const Dungeon& d, const int ax, const int ay)
{
  std::vector<int> dist (Dungeon::WIDTH * Dungeon::HEIGHT, -1);
  std::vector<std::pair<int, int>> queue = {{ax, ay}};
  dist[ay * Dungeon::WIDTH + ax] = 0;
  for (size_t h = 0; h < queue.size (); h++)
    {
      const auto [x, y] = queue[h];
      for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++)
          {
            const int nx = x + dx, ny = y + dy;
            if (nx < 0 || nx >= Dungeon::WIDTH || ny < 0
                || ny >= Dungeon::HEIGHT
                || d.GetTile (nx, ny) != Tile::Floor
                || dist[ny * Dungeon::WIDTH + nx] != -1)
              continue;
            dist[ny * Dungeon::WIDTH + nx] = dist[y * Dungeon::WIDTH + x] + 1;
            queue.emplace_back (nx, ny);
          }
    }
  return dist;
}

TEST_F (DuelEngineTests, SameGateArrivalsAreSpacedAlongTheWayIn)
{
  /* N duellists through ONE gate (engine batch item 15): distinct floor
     tiles, participant i exactly DUEL_SPAWN_SPACING * i walking steps from
     the gate mouth, and participant 0 exactly where a solo entrant stands.
     Repeated over several arenas so the rule is not checked on one map.  */
  for (const std::string seed : {"duel-parity-1", "parity-equip", "arena-a",
                                 "arena-b", "arena-c"})
    for (const std::string dir : {"north", "south", "east", "west"})
      {
        auto setups = TwoSetups (dir);
        setups.push_back (setups[1]);
        setups.push_back (setups[1]);
        auto game = DungeonGame::CreateDuel (seed, DEPTH, setups, VISIT);
        auto solo = DungeonGame::CreateMulti (seed, DEPTH, {setups[0]});
        SCOPED_TRACE (seed + " " + dir);

        ASSERT_EQ (game.GetPlayerX (0), solo.GetPlayerX (0));
        ASSERT_EQ (game.GetPlayerY (0), solo.GetPlayerY (0));

        const auto dist = WalkDistances (game.GetDungeon (),
                                         game.GetPlayerX (0),
                                         game.GetPlayerY (0));
        for (int i = 1; i < game.GetPlayerCount (); i++)
          {
            const int x = game.GetPlayerX (i), y = game.GetPlayerY (i);
            EXPECT_EQ (game.GetDungeon ().GetTile (x, y), Tile::Floor);
            EXPECT_EQ (dist[y * Dungeon::WIDTH + x],
                       DungeonGame::DUEL_SPAWN_SPACING * i);
            for (int j = 0; j < i; j++)
              EXPECT_FALSE (x == game.GetPlayerX (j)
                            && y == game.GetPlayerY (j));
          }
      }
}

TEST_F (DuelEngineTests, CoopSameGateStillUsesTheRingScan)
{
  /* The spacing is a duel rule.  The same two setups in a co-op run keep
     the section 2a placement: the second is one tile from the mouth.  */
  auto game = DungeonGame::CreateMulti (SEED, DEPTH, TwoSetups ());
  EXPECT_EQ (game.GetPlayerX (0), 56);
  EXPECT_EQ (game.GetPlayerY (0), 38);
  EXPECT_EQ (game.GetPlayerX (1), 56);
  EXPECT_EQ (game.GetPlayerY (1), 37);
}

TEST_F (DuelEngineTests, AbsentDuellistLosesImmediately)
{
  auto game = DungeonGame::CreateDuel (SEED, DEPTH, TwoSetups (), VISIT);
  PlayRound (game, WaitAction (), WaitAction (), 0);
  ASSERT_EQ (game.GetDuelWinner (), -1);

  game.MarkAbsent (1);
  EXPECT_TRUE (game.IsGameOver ());
  EXPECT_EQ (game.GetDuelWinner (), 0);
}

/* ************************************************************************ */

/**
 * The move layer: hosting a duel escrows the host's stake, joining matches
 * it, and every path that ends a duel without a winner gives the gold
 * back (SPEC_multiplayer_pvp.md section 5).
 */
class DuelMoveTests : public DBTest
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

  /** Runs only the timeout pass for a block at `height`.  */
  void RunTimeouts (const unsigned height)
  {
    MoveProcessor proc (GetHandle (), height, nextVisitId,
                        "blk" + std::to_string (height));
    proc.ProcessAll (Json::Value (Json::arrayValue));
  }

  void SetUp () override
  {
    ProcessMove ("alice", R"({"r": {}})");
    ProcessMove ("bob", R"({"r": {}})");
    ProcessMove ("alice", R"({"d": {"depth": 3, "dir": "east"}})",
                 200, "seed123");
    Execute ("UPDATE `segments` SET `confirmed` = 1, `max_players` = 2"
             " WHERE `world_x` = 1 AND `world_y` = 0");
    Execute ("UPDATE `players` SET `gold` = 100");
  }

  int64_t Gold (const std::string& name)
  {
    return QueryInt (
      "SELECT `gold` FROM `players` WHERE `name` = '" + name + "'");
  }

  /** The rowid of a player's first row of `itemId`, 0 if they hold none.  */
  int64_t RowOf (const std::string& name, const std::string& itemId)
  {
    return QueryInt (
      "SELECT COALESCE(MIN(`rowid`), 0) FROM `inventory`"
      " WHERE `name` = '" + name + "' AND `item_id` = '" + itemId + "'");
  }

  /** The visit holding a row in escrow, 0 when it is free.  */
  int64_t EscrowOf (const int64_t rowid)
  {
    return QueryInt (
      "SELECT COALESCE(`escrowed_visit`, 0) FROM `inventory`"
      " WHERE `rowid` = " + std::to_string (rowid));
  }

  std::string OwnerOf (const int64_t rowid)
  {
    return QueryString (
      "SELECT `name` FROM `inventory`"
      " WHERE `rowid` = " + std::to_string (rowid));
  }

  /** 1 when the row still exists at all.  Checked before reading escrow,
      so a guard that let a DELETE through fails the assertion instead of
      aborting inside QueryInt on a row that is gone.  */
  int64_t RowExists (const int64_t rowid)
  {
    return QueryInt (
      "SELECT COUNT(*) FROM `inventory`"
      " WHERE `rowid` = " + std::to_string (rowid));
  }

  int64_t BagRows (const std::string& name)
  {
    return QueryInt (
      "SELECT COUNT(*) FROM `inventory`"
      " WHERE `name` = '" + name + "' AND `slot` = 'bag'");
  }

};

/* ===================================================================== *
 * Item stakes (docs/PVP_item_staking_checklist.md).                     *
 *                                                                       *
 * A fresh character's bag holds exactly one row, 3 health potions worth  *
 * 15 each; the sword and armor they register with are EQUIPPED, and      *
 * decision 1 says equipped gear is not stakeable until it is unequipped. *
 * ===================================================================== */

TEST_F (DuelMoveTests, HostingADuelEscrowsItems)
{
  const int64_t potions = RowOf ("alice", "health_potion");
  ASSERT_GT (potions, 0);

  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake_items": [)"
                        + std::to_string (potions) + R"(]}})", 300);

  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 1);
  EXPECT_EQ (EscrowOf (potions), 1);
  /* Escrow does not change hands: the row is still alice's, and keeps its
     rowid, which is what lets a void return the exact object.  */
  EXPECT_EQ (OwnerOf (potions), "alice");
  EXPECT_EQ (Gold ("alice"), 100);
}

TEST_F (DuelMoveTests, StakingItemsOutsideADuelRejected)
{
  const int64_t potions = RowOf ("alice", "health_potion");
  ProcessMove ("alice", R"({"v": {"dir": "east", "stake_items": [)"
                        + std::to_string (potions) + R"(]}})", 300);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 0);
  EXPECT_EQ (EscrowOf (potions), 0);
}

TEST_F (DuelMoveTests, StakingEquippedGearRejected)
{
  /* The sword is in the weapon slot at registration.  Wagering it means
     unequipping first; that is the whole of decision 1.  */
  const int64_t sword = RowOf ("alice", "short_sword");
  ASSERT_EQ (QueryString ("SELECT `slot` FROM `inventory`"
                          " WHERE `rowid` = " + std::to_string (sword)),
             "weapon");

  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake_items": [)"
                        + std::to_string (sword) + R"(]}})", 300);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 0);
  EXPECT_EQ (EscrowOf (sword), 0);
}

TEST_F (DuelMoveTests, UnequippedGearCanBeStaked)
{
  const int64_t sword = RowOf ("alice", "short_sword");
  ProcessMove ("alice", R"({"uq": {"rowid": )"
                        + std::to_string (sword) + R"(}})", 290);
  ASSERT_EQ (QueryString ("SELECT `slot` FROM `inventory`"
                          " WHERE `rowid` = " + std::to_string (sword)),
             "bag");

  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake_items": [)"
                        + std::to_string (sword) + R"(]}})", 300);
  EXPECT_EQ (EscrowOf (sword), 1);
}

TEST_F (DuelMoveTests, StakingAnotherPlayersRowRejected)
{
  const int64_t alicePotions = RowOf ("alice", "health_potion");
  ProcessMove ("bob", R"({"v": {"dir": "east", "mode": "duel",
                                "stake_items": [)"
                      + std::to_string (alicePotions) + R"(]}})", 300);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 0);
  EXPECT_EQ (EscrowOf (alicePotions), 0);
}

TEST_F (DuelMoveTests, StakingTheSameRowTwiceRejected)
{
  const int64_t potions = RowOf ("alice", "health_potion");
  const std::string r = std::to_string (potions);
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake_items": [)" + r + ", " + r
                        + R"(]}})", 300);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 0);
  EXPECT_EQ (EscrowOf (potions), 0);
}

/* The three guards below are DEFENCE IN DEPTH, and the tests have to say so
   to be worth anything.  moveparser.cpp already refuses every
   inventory-mutating move for the whole life of a visit (PlayerInActiveVisit,
   lines 1276 onwards) because the settlement replay needs stats and inventory
   frozen, and escrow only exists while a duel visit is live.  So going
   through `v` and then `di` proves nothing about escrow: the parser refuses
   it either way, and these tests passed with RowInEscrow hardwired to false.

   They therefore escrow the row DIRECTLY and leave the player free, which is
   the state the guards exist for: escrow outliving visit state, through a
   bug or a future change that decouples the two.  That is a state the move
   layer cannot currently reach, and the point of the guard is that property
   is not silently destroyed if it ever can.  */

TEST_F (DuelMoveTests, EscrowedRowCannotBeDiscardedEvenOutsideAVisit)
{
  const int64_t potions = RowOf ("alice", "health_potion");
  Execute ("UPDATE `inventory` SET `escrowed_visit` = 99"
           " WHERE `rowid` = " + std::to_string (potions));

  ProcessMove ("alice", R"({"di": {"rowid": )"
                        + std::to_string (potions) + R"(}})", 310);

  ASSERT_EQ (RowExists (potions), 1) << "the escrowed row was destroyed";
  EXPECT_EQ (EscrowOf (potions), 99);
  EXPECT_EQ (OwnerOf (potions), "alice");
}

TEST_F (DuelMoveTests, EscrowedRowCannotBeEquippedEvenOutsideAVisit)
{
  const int64_t sword = RowOf ("alice", "short_sword");
  ProcessMove ("alice", R"({"uq": {"rowid": )"
                        + std::to_string (sword) + R"(}})", 290);
  Execute ("UPDATE `inventory` SET `escrowed_visit` = 99"
           " WHERE `rowid` = " + std::to_string (sword));

  ProcessMove ("alice", R"({"eq": {"rowid": )"
                        + std::to_string (sword)
                        + R"(, "slot": "weapon"}})", 310);

  EXPECT_EQ (QueryString ("SELECT `slot` FROM `inventory`"
                          " WHERE `rowid` = " + std::to_string (sword)),
             "bag");
}

TEST_F (DuelMoveTests, EscrowedPotionsCannotBeDrunkEvenOutsideAVisit)
{
  const int64_t potions = RowOf ("alice", "health_potion");
  Execute ("UPDATE `players` SET `hp` = 10 WHERE `name` = 'alice'");
  Execute ("UPDATE `inventory` SET `escrowed_visit` = 99"
           " WHERE `rowid` = " + std::to_string (potions));

  ProcessMove ("alice", R"({"ui": {"item": "health_potion"}})", 310);

  EXPECT_EQ (QueryInt ("SELECT `quantity` FROM `inventory`"
                       " WHERE `rowid` = " + std::to_string (potions)), 3);
}

/* And the belt as well as the braces: hosting a duel does lock the row, and
   the move layer does refuse the discard.  This one passes for the parser's
   reason, which is fine as long as it is not mistaken for the guard.  */
TEST_F (DuelMoveTests, HostingLocksTheRowAndTheMoveLayerRefusesTheDiscard)
{
  const int64_t potions = RowOf ("alice", "health_potion");
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake_items": [)"
                        + std::to_string (potions) + R"(]}})", 300);
  ASSERT_EQ (EscrowOf (potions), 1);

  ProcessMove ("alice", R"({"di": {"rowid": )"
                        + std::to_string (potions) + R"(}})", 310);

  ASSERT_EQ (RowExists (potions), 1) << "the staked row was destroyed";
  EXPECT_EQ (EscrowOf (potions), 1);
  EXPECT_EQ (OwnerOf (potions), "alice");
}

TEST_F (DuelMoveTests, CancellingAnOpenDuelReturnsTheExactRows)
{
  const int64_t potions = RowOf ("alice", "health_potion");
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake_items": [)"
                        + std::to_string (potions) + R"(]}})", 300);
  ASSERT_EQ (EscrowOf (potions), 1);

  ProcessMove ("alice", R"({"lv": {"id": 1}})", 310);

  EXPECT_EQ (EscrowOf (potions), 0);
  EXPECT_EQ (OwnerOf (potions), "alice");
}

TEST_F (DuelMoveTests, ExpiringAnItemOnlyDuelReleasesTheEscrow)
{
  /* An item-only duel has a pot of 0, which every gold-shaped refund path
     used to skip.  The rows would have stayed locked forever with nothing
     to surface it.  */
  const int64_t potions = RowOf ("alice", "health_potion");
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake_items": [)"
                        + std::to_string (potions) + R"(]}})", 300);
  ASSERT_EQ (EscrowOf (potions), 1);
  ASSERT_EQ (QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1"), 0);

  RunTimeouts (300 + MoveProcessor::VISIT_OPEN_TIMEOUT);

  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "expired");
  EXPECT_EQ (EscrowOf (potions), 0);
}

TEST_F (DuelMoveTests, VoidingADuelReturnsBothSidesRows)
{
  const int64_t alicePotions = RowOf ("alice", "health_potion");
  const int64_t bobPotions = RowOf ("bob", "health_potion");
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake_items": [)"
                        + std::to_string (alicePotions) + R"(]}})", 300);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east", "stake_items": [)"
                      + std::to_string (bobPotions) + R"(]}})", 310);
  ASSERT_EQ (EscrowOf (alicePotions), 1);
  ASSERT_EQ (EscrowOf (bobPotions), 1);

  RunTimeouts (310 + MoveProcessor::DUEL_ABANDON_TIMEOUT);

  EXPECT_EQ (EscrowOf (alicePotions), 0);
  EXPECT_EQ (EscrowOf (bobPotions), 0);
  EXPECT_EQ (OwnerOf (alicePotions), "alice");
  EXPECT_EQ (OwnerOf (bobPotions), "bob");
}

TEST_F (DuelMoveTests, ItemWorthCountsTowardTheFloor)
{
  /* 3 health potions at 15 each clears a floor of 40; gold need not be
     involved at all (decision 2).  */
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 50, "min_stake": 40}})", 300);
  const int64_t bobPotions = RowOf ("bob", "health_potion");
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east", "stake": 0,
                                "stake_items": [)"
                      + std::to_string (bobPotions) + R"(]}})", 310);

  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visit_participants`"
                       " WHERE `visit_id` = 1"), 2);
  EXPECT_EQ (EscrowOf (bobPotions), 1);
  EXPECT_EQ (Gold ("bob"), 100);
}

TEST_F (DuelMoveTests, ItemWorthBelowTheFloorIsRefused)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 50, "min_stake": 50}})", 300);
  const int64_t bobPotions = RowOf ("bob", "health_potion");
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east", "stake": 0,
                                "stake_items": [)"
                      + std::to_string (bobPotions) + R"(]}})", 310);

  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visit_participants`"
                       " WHERE `visit_id` = 1"), 1);
  EXPECT_EQ (EscrowOf (bobPotions), 0);
}

TEST_F (DuelMoveTests, JoinRefusedWhenTheWinningsWouldNotFit)
{
  /* The full bag is made impossible at entry rather than resolved at
     settlement, because settlement always closes and the loot path's
     answer to an overflow is to drop it.  */
  const int64_t aliceSword = RowOf ("alice", "short_sword");
  ProcessMove ("alice", R"({"uq": {"rowid": )"
                        + std::to_string (aliceSword) + R"(}})", 290);
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake_items": [)"
                        + std::to_string (aliceSword) + R"(]}})", 300);
  ASSERT_EQ (EscrowOf (aliceSword), 1);

  /* Fill bob's bag to the brim with rows nothing can merge into.  */
  for (int i = 0; i < MAX_INVENTORY; i++)
    Execute ("INSERT INTO `inventory` (`name`, `item_id`, `quantity`,"
             " `slot`) VALUES ('bob', 'dagger', 1, 'bag')");
  ASSERT_GE (BagRows ("bob"), MAX_INVENTORY);

  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 310);

  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visit_participants`"
                       " WHERE `visit_id` = 1"), 1);
}

TEST_F (DuelMoveTests, HostingADuelEscrowsTheStake)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 30}})", 300);

  EXPECT_EQ (QueryString ("SELECT `mode` FROM `visits` WHERE `id` = 1"),
             "duel");
  EXPECT_EQ (QueryInt ("SELECT `stake` FROM `visits` WHERE `id` = 1"), 30);
  EXPECT_EQ (QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1"), 30);
  EXPECT_EQ (Gold ("alice"), 70);
}

TEST_F (DuelMoveTests, CoopVisitIsUnchanged)
{
  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300);

  EXPECT_EQ (QueryString ("SELECT `mode` FROM `visits` WHERE `id` = 1"),
             "coop");
  EXPECT_EQ (QueryInt ("SELECT `stake` FROM `visits` WHERE `id` = 1"), 0);
  EXPECT_EQ (QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1"), 0);
  EXPECT_EQ (Gold ("alice"), 100);
}

TEST_F (DuelMoveTests, StakeOutsideADuelRejected)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "stake": 30}})", 300);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 0);
  EXPECT_EQ (Gold ("alice"), 100);
}

TEST_F (DuelMoveTests, UnknownModeRejected)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "brawl"}})", 300);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 0);
}

TEST_F (DuelMoveTests, NegativeStakeRejected)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": -5}})", 300);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 0);
}

TEST_F (DuelMoveTests, UnaffordableStakeRejected)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 500}})", 300);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 0);
  EXPECT_EQ (Gold ("alice"), 100);
}

TEST_F (DuelMoveTests, DuelNeedsATwoPlayerArena)
{
  Execute ("UPDATE `segments` SET `max_players` = 3"
           " WHERE `world_x` = 1 AND `world_y` = 0");
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 10}})", 300);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 0);
  EXPECT_EQ (Gold ("alice"), 100);
}

TEST_F (DuelMoveTests, JoiningMatchesTheStake)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 30}})", 300);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);

  EXPECT_EQ (QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1"), 60);
  EXPECT_EQ (Gold ("alice"), 70);
  EXPECT_EQ (Gold ("bob"), 70);
  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "active");
}

TEST_F (DuelMoveTests, JoinerWhoCannotCoverTheStakeIsRejected)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 90}})", 300);
  Execute ("UPDATE `players` SET `gold` = 10 WHERE `name` = 'bob'");
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);

  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_participants` WHERE `visit_id` = 1"), 1);
  EXPECT_EQ (QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1"), 90);
  EXPECT_EQ (Gold ("bob"), 10);
}

/* Asymmetric stakes (spec section 5): the host sets a floor, not a price,
   so an underdog can take a cheap shot at a strong opponent.  */

TEST_F (DuelMoveTests, ChallengerMayStakeLessThanTheHost)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 50, "min_stake": 10}})", 300);
  ASSERT_EQ (Gold ("alice"), 50);
  EXPECT_EQ (QueryInt ("SELECT `min_stake` FROM `visits` WHERE `id` = 1"), 10);

  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east", "stake": 10}})", 310);

  EXPECT_EQ (Gold ("bob"), 90);
  EXPECT_EQ (QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1"), 60);
  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "active");
}

TEST_F (DuelMoveTests, ChallengerBelowTheFloorIsRefused)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 50, "min_stake": 10}})", 300);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east", "stake": 9}})", 310);

  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_participants` WHERE `visit_id` = 1"), 1);
  EXPECT_EQ (Gold ("bob"), 100);
  EXPECT_EQ (QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1"), 50);
}

TEST_F (DuelMoveTests, ChallengerMayOutstakeTheHost)
{
  /* The floor is a minimum, not a maximum: nothing stops the challenger
     putting up more than the host did.  */
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 10, "min_stake": 0}})", 300);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east", "stake": 80}})", 310);

  EXPECT_EQ (Gold ("bob"), 20);
  EXPECT_EQ (QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1"), 90);
}

TEST_F (DuelMoveTests, AFloorAboveTheHostsOwnStakeIsRefused)
{
  /* Asking the challenger to risk more than you do is the wrong way round.  */
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 10, "min_stake": 20}})", 300);

  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 0);
  EXPECT_EQ (Gold ("alice"), 100);
}

TEST_F (DuelMoveTests, OmittedJoinStakeStillMeansMatchTheHost)
{
  /* Every duel before asymmetric stakes existed sent no stake on `j`.  */
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 30}})", 300);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 310);

  EXPECT_EQ (Gold ("bob"), 70);
  EXPECT_EQ (QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1"), 60);
  EXPECT_EQ (QueryInt ("SELECT `min_stake` FROM `visits` WHERE `id` = 1"), 30);
}

TEST_F (DuelMoveTests, StakingMoreThanYouHoldIsRefused)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 50, "min_stake": 0}})", 300);
  Execute ("UPDATE `players` SET `gold` = 5 WHERE `name` = 'bob'");
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east", "stake": 40}})", 310);

  EXPECT_EQ (QueryInt (
    "SELECT COUNT(*) FROM `visit_participants` WHERE `visit_id` = 1"), 1);
  EXPECT_EQ (Gold ("bob"), 5);
}

TEST_F (DuelMoveTests, EachParticipantEscrowsTheirOwnAmount)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 50, "min_stake": 5}})", 300);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east", "stake": 5}})", 310);

  EXPECT_EQ (QueryInt (
    "SELECT `stake` FROM `visit_participants`"
    " WHERE `visit_id` = 1 AND `name` = 'alice'"), 50);
  EXPECT_EQ (QueryInt (
    "SELECT `stake` FROM `visit_participants`"
    " WHERE `visit_id` = 1 AND `name` = 'bob'"), 5);
}

TEST_F (DuelMoveTests, AVoidedUnevenDuelRefundsEachTheirOwnStake)
{
  /* A proportional split would hand the underdog back more than they put
     in, at the expense of the player who risked more.  */
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 50, "min_stake": 5}})", 300);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east", "stake": 5}})", 310);
  ASSERT_EQ (Gold ("alice"), 50);
  ASSERT_EQ (Gold ("bob"), 95);

  RunTimeouts (310 + MoveProcessor::DUEL_ABANDON_TIMEOUT);

  EXPECT_EQ (QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1"), 0);
  EXPECT_EQ (Gold ("alice"), 100);
  EXPECT_EQ (Gold ("bob"), 100);
}

TEST_F (DuelMoveTests, CancellingAnOpenDuelRefundsTheHost)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 30}})", 300);
  ASSERT_EQ (Gold ("alice"), 70);

  ProcessMove ("alice", R"({"lv": {"id": 1}})", 310);

  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "cancelled");
  EXPECT_EQ (QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1"), 0);
  EXPECT_EQ (Gold ("alice"), 100);
}

TEST_F (DuelMoveTests, ExpiringAnOpenDuelRefundsTheHost)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 30}})", 300);
  ASSERT_EQ (Gold ("alice"), 70);

  RunTimeouts (300 + MoveProcessor::VISIT_OPEN_TIMEOUT);

  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "expired");
  EXPECT_EQ (QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1"), 0);
  EXPECT_EQ (Gold ("alice"), 100);
}

TEST_F (DuelMoveTests, UnsettleableDuelIsVoidedAndRefunded)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 30}})", 300);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);
  ASSERT_EQ (Gold ("alice"), 70);
  ASSERT_EQ (Gold ("bob"), 70);

  /* Neither side ever settles: both vanished, so the pot would be locked
     forever.  It is returned and the duel is void (spec section 12.5).  */
  RunTimeouts (301 + MoveProcessor::DUEL_ABANDON_TIMEOUT);

  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "voided");
  EXPECT_EQ (QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1"), 0);
  EXPECT_EQ (Gold ("alice"), 100);
  EXPECT_EQ (Gold ("bob"), 100);
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'alice'"), 0);

  /* Nobody was moved and nobody was penalised: a void is not a death.  */
  EXPECT_EQ (QueryInt (
    "SELECT `deaths` FROM `players` WHERE `name` = 'alice'"), 0);
  EXPECT_EQ (QueryInt (
    "SELECT `deaths` FROM `players` WHERE `name` = 'bob'"), 0);
}

TEST_F (DuelMoveTests, CheckpointingDuelIsNotVoided)
{
  /* The void counts SILENCE, not age (spec decision 5).  A duel that runs
     long but keeps checkpointing is alive, and must not be voided out from
     under the players -- the pot is theirs to fight for.  */
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 30}})", 300);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);

  /* A checkpoint well after the duel started, but before the window.  */
  const unsigned late = 301 + MoveProcessor::DUEL_ABANDON_TIMEOUT - 10;
  ProcessMove ("bob",
               R"({"sc": {"id": 1, "h": ")" + std::string (64, 'a')
               + R"(", "n": 0}})", late);

  /* Past the point where AGE alone would have voided it.  */
  RunTimeouts (301 + MoveProcessor::DUEL_ABANDON_TIMEOUT);
  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "active");
  EXPECT_EQ (QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1"), 60);

  /* Once the checkpoint itself goes that stale, the duel is gone.  */
  RunTimeouts (late + MoveProcessor::DUEL_ABANDON_TIMEOUT);
  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "voided");
  EXPECT_EQ (Gold ("alice"), 100);
  EXPECT_EQ (Gold ("bob"), 100);
}

/* A duellist who submits a join and then never runs a client used to leave
   no consent on file at all. The other side could not fight (a round needs
   both commits), could not concede (conceding is a move, and a move needs a
   round to close) and could not settle (a settle with no confirm from the
   opponent is refused outright). Their stake sat locked until the
   DUEL_ABANDON_TIMEOUT void a thousand blocks later, which is a cheap grief
   to run against someone else's stake over and over.

   Activation now records the consent the join already implies.  */

TEST_F (DuelMoveTests, ActivationRecordsAnOpeningConfirmForBothSides)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 10}})", 300);
  /* Open, not yet active: nobody has consented to anything.  */
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `settle_confirms`"
                       " WHERE `visit_id` = 1"), 0);

  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east", "stake": 10}})", 310);

  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `settle_confirms`"
                       " WHERE `visit_id` = 1 AND `len` = 0"), 2);
  /* Measured from ACTIVATION, not from the host's `v`: a host who consented
     when the lobby opened would already be stale by the time a challenger
     arrived, and could be abandoned on the spot.  */
  EXPECT_EQ (QueryInt ("SELECT MIN(`height`) FROM `settle_confirms`"
                       " WHERE `visit_id` = 1"), 310);
  EXPECT_EQ (QueryString ("SELECT `hash` FROM `settle_confirms`"
                          " WHERE `visit_id` = 1 AND `name` = 'alice'"),
             QueryString ("SELECT `hash` FROM `settle_confirms`"
                          " WHERE `visit_id` = 1 AND `name` = 'bob'"));
}

TEST_F (DuelMoveTests, AVanishedJoinerGoesStaleLikeAnyOther)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 10}})", 300);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east", "stake": 10}})", 310);

  /* bob never sends one of his own. His opening confirm is what ages, and
     once it is older than the window alice can abandon from it -- the same
     path a partner who played and then stopped goes through.  */
  const int64_t age = QueryInt (
      "SELECT `height` FROM `settle_confirms`"
      " WHERE `visit_id` = 1 AND `name` = 'bob'");
  EXPECT_EQ (age, 310);
  EXPECT_EQ (QueryInt ("SELECT `len` FROM `settle_confirms`"
                       " WHERE `visit_id` = 1 AND `name` = 'bob'"), 0);

  /* Nothing here settles the duel (that needs a real log); what matters is
     that the consent EXISTS to go stale against, which is precisely what
     was missing.  */
  RunTimeouts (310 + MoveProcessor::ABANDON_WINDOW_BLOCKS + 1);
  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "active");
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `settle_confirms`"
                       " WHERE `visit_id` = 1"), 2);
}

TEST_F (DuelMoveTests, CoopVisitDoesNotTimeOutOnAConfirmedSegment)
{
  /* The duel void must not have introduced a timeout for co-op runs,
     which deliberately never expire on a confirmed segment.  */
  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 300);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);

  RunTimeouts (301 + MoveProcessor::DUEL_ABANDON_TIMEOUT);

  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "active");
}

/* The fog flag (SPEC_psi_fog_duels.md section 2, build step 1): a duel
   opened with `"fog": true` records it on the visit row, and nothing
   else may carry it.  Only the flag exists so far; these tests pin the
   move layer and the RPC, not any fog rule of play.  */

TEST_F (DuelMoveTests, FogDuelIsStored)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 30, "fog": true}})", 300);

  EXPECT_EQ (QueryInt ("SELECT `fog` FROM `visits` WHERE `id` = 1"), 1);
  EXPECT_EQ (QueryString ("SELECT `mode` FROM `visits` WHERE `id` = 1"),
             "duel");
  EXPECT_EQ (QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1"), 30);
  EXPECT_EQ (Gold ("alice"), 70);
}

TEST_F (DuelMoveTests, FogIsFixedForTheVisitsLife)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 30, "fog": true}})", 300);
  ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);

  ASSERT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "active");
  EXPECT_EQ (QueryInt ("SELECT `fog` FROM `visits` WHERE `id` = 1"), 1);
  EXPECT_EQ (QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1"), 60);
}

TEST_F (DuelMoveTests, FogDefaultsToOff)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 30}})", 300);
  EXPECT_EQ (QueryInt ("SELECT `fog` FROM `visits` WHERE `id` = 1"), 0);

  ProcessMove ("alice", R"({"lv": {"id": 1}})", 301);
  ProcessMove ("alice", R"({"v": {"dir": "east"}})", 302);
  EXPECT_EQ (QueryString ("SELECT `mode` FROM `visits` WHERE `id` = 2"),
             "coop");
  EXPECT_EQ (QueryInt ("SELECT `fog` FROM `visits` WHERE `id` = 2"), 0);
}

TEST_F (DuelMoveTests, FogFalseIsAnOrdinaryVisit)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 30, "fog": false}})", 300);
  EXPECT_EQ (QueryInt ("SELECT `fog` FROM `visits` WHERE `id` = 1"), 0);
  EXPECT_EQ (Gold ("alice"), 70);

  /* An explicit false asks for nothing, so co-op may carry it too.  */
  ProcessMove ("alice", R"({"lv": {"id": 1}})", 301);
  ProcessMove ("alice", R"({"v": {"dir": "east", "fog": false}})", 302);
  EXPECT_EQ (QueryString ("SELECT `mode` FROM `visits` WHERE `id` = 2"),
             "coop");
  EXPECT_EQ (QueryInt ("SELECT `fog` FROM `visits` WHERE `id` = 2"), 0);
}

TEST_F (DuelMoveTests, FogOnACoopVisitRejected)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "fog": true}})", 300);
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "coop",
                                  "fog": true}})", 301);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 0);
}

TEST_F (DuelMoveTests, NonBooleanFogRejected)
{
  for (const std::string fog : {"1", "0", "\"true\"", "null", "{}", "[]"})
    {
      ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                      "stake": 30, "fog": )" + fog + "}}",
                   300);
      EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 0)
          << "fog = " << fog;
      EXPECT_EQ (Gold ("alice"), 100) << "fog = " << fog;
    }
}

TEST_F (DuelMoveTests, FogIsShownByTheRpc)
{
  ProcessMove ("alice", R"({"v": {"dir": "east", "mode": "duel",
                                  "stake": 30, "fog": true}})", 300);
  ProcessMove ("bob", R"({"v": {"dir": "east", "mode": "duel",
                                "stake": 30}})", 301);

  const StateJsonExtractor ext (GetHandle ());

  const Json::Value list = ext.ListVisits ("");
  ASSERT_EQ (list.size (), 2u);
  ASSERT_TRUE (list[0]["fog"].isBool ());
  EXPECT_TRUE (list[0]["fog"].asBool ());
  ASSERT_TRUE (list[1]["fog"].isBool ());
  EXPECT_FALSE (list[1]["fog"].asBool ());

  const Json::Value fogged = ext.GetVisitInfo (1);
  ASSERT_TRUE (fogged["fog"].isBool ());
  EXPECT_TRUE (fogged["fog"].asBool ());
  EXPECT_EQ (fogged["mode"].asString (), "duel");

  const Json::Value open = ext.GetVisitInfo (2);
  ASSERT_TRUE (open["fog"].isBool ());
  EXPECT_FALSE (open["fog"].asBool ());
}

/* ************************************************************************ */

/**
 * Settlement: the winner takes the pot and the duel XP, the loser takes
 * the ordinary death outcome, and the GSP recomputes the winner rather
 * than believing either claim (spec sections 5, 5a and 7).
 */
class DuelSettleTests : public DuelMoveTests
{

protected:

  /** The log the duel produced, and the game it produced it on.  */
  std::vector<LoggedAction> log;

  /** Whether the duel under test is a fog duel (FogSettleTests).  */
  virtual bool Fog () const { return false; }

  void SetUp () override
  {
    DuelMoveTests::SetUp ();
    ProcessMove ("alice",
                 std::string (R"({"v": {"dir": "east", "mode": "duel",
                                        "stake": 30)")
                 + (Fog () ? R"(, "fog": true)" : "") + "}}", 300);
    ProcessMove ("bob", R"({"j": {"id": 1, "dir": "east"}})", 301);
  }

  /** Rebuilds the duel exactly as the settlement replay will.  */
  DungeonGame BuildDuel ()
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
    return DungeonGame::CreateDuel (seed, depth, setups, 1, constraints,
                                    Fog (), RunSalt (1, QueryString (
        "SELECT IFNULL(`started_hash`, '') FROM `visits` WHERE `id` = 1")));
  }

  /**
   * Fights the duel out: both bump into each other every round until one
   * dies.  Fills `log` with the merged log, commit and reveal entries
   * included, and returns the finished game.
   */
  DungeonGame FightToTheDeath ()
  {
    auto game = BuildDuel ();
    log.clear ();

    for (int r = 0; r < 200 && !game.IsGameOver (); r++)
      {
        const int t = game.GetRoundIndex ();
        std::vector<Action> acts (2);
        for (int i = 0; i < 2; i++)
          {
            const int other = 1 - i;
            const int dx = game.GetPlayerX (other) - game.GetPlayerX (i);
            const int dy = game.GetPlayerY (other) - game.GetPlayerY (i);
            acts[i] = (dx == 0 && dy == 0)
                ? WaitAction ()
                : MoveAction (dx > 0 ? 1 : (dx < 0 ? -1 : 0),
                              dy > 0 ? 1 : (dy < 0 ? -1 : 0));
          }

        for (int i = 0; i < 2; i++)
          {
            const auto c = CommitAction (
                DuelCommitHash (1, t, i, acts[i], Salt (t * 2 + i)));
            EXPECT_TRUE (game.ProcessAction (i, c));
            log.push_back ({i, c});
          }
        for (int i = 0; i < 2; i++)
          {
            const auto rv = RevealAction (Salt (t * 2 + i));
            EXPECT_TRUE (game.ProcessAction (i, rv));
            log.push_back ({i, rv});
          }
        for (int i = 0; i < 2; i++)
          {
            if (game.IsGameOver () || !game.IsPlayerActive (i))
              continue;
            EXPECT_TRUE (game.ProcessAction (i, acts[i]));
            log.push_back ({i, acts[i]});
          }
      }
    return game;
  }

  /** The wire JSON for a merged log carrying duel entries.  */
  static std::string LogJson (const std::vector<LoggedAction>& entries)
  {
    Json::Value arr (Json::arrayValue);
    for (const auto& la : entries)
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
          case Action::Type::Travel:
            a["type"] = "travel";
            a["dx"] = la.action.dx;
            a["dy"] = la.action.dy;
            break;
          case Action::Type::Wait:
            a["type"] = "wait";
            break;
          case Action::Type::UseItem:
            a["type"] = "use";
            a["item"] = la.action.itemId;
            break;
          case Action::Type::EnterGate:
            a["type"] = "gate";
            break;
          case Action::Type::Commit:
            a["type"] = "commit";
            a["h"] = la.action.hex;
            break;
          case Action::Type::Reveal:
            a["type"] = "reveal";
            a["s"] = la.action.hex;
            break;
          default:
            ADD_FAILURE () << "unexpected action in a duel log";
            break;
          }
        arr.append (a);
      }
    Json::StreamWriterBuilder wb;
    wb["indentation"] = "";
    return Json::writeString (wb, arr);
  }

  /** The claims a correct client computes for a finished duel.  */
  std::string ClaimsFor (const DungeonGame& game)
  {
    std::vector<int64_t> damages;
    for (int i = 0; i < game.GetPlayerCount (); i++)
      damages.push_back (game.GetDamageDealt (i));
    const auto xp = SplitPool (game.GetXpPool (), damages);
    const auto gold = SplitPool (game.GetKillGoldPool (), damages);
    const int winner = game.GetDuelWinner ();
    const int loser = winner == 0 ? 1 : 0;
    const char* names[] = {"alice", "bob"};

    const int64_t loserLevel = QueryInt (
      "SELECT `level` FROM `players` WHERE `name` = '"
      + std::string (names[loser]) + "'");
    const int64_t pot = QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1");

    std::string out = "[";
    for (int i = 0; i < 2; i++)
      {
        if (i > 0)
          out += ",";
        const bool won = i == winner;
        out += R"({"p": ")" + std::string (names[i]) + R"(", "survived": )"
             + (won ? "true" : "false")
             + R"(, "xp": )"
             + std::to_string (xp[i]
                 + (won ? MoveProcessor::DUEL_XP_BASE * loserLevel : 0))
             + R"(, "gold": )"
             + std::to_string (game.GetTotalGold (i) + gold[i]
                               + (won ? pot : 0))
             + R"(, "kills": )" + std::to_string (game.GetTotalKills (i))
             + R"(, "duel": ")" + (won ? "won" : "lost") + R"("})";
      }
    return out + "]";
  }

  void Confirm (const std::string& name, const std::string& hash,
                const int64_t n, const unsigned height = 400)
  {
    ProcessMove (name,
                 R"({"sc": {"id": 1, "h": ")" + hash
                 + R"(", "n": )" + std::to_string (n) + "}}", height);
  }

  void Settle (const std::string& name, const std::string& claims,
               const std::string& actions, const unsigned height = 401,
               const int64_t soloFrom = -1)
  {
    const std::string solo = soloFrom < 0 ? ""
        : R"(, "solo_from": )" + std::to_string (soloFrom);
    ProcessMove (name,
                 R"({"s": {"id": 1, "results": )" + claims
                 + R"(, "actions": )" + actions + solo + "}}", height);
  }

};

TEST_F (DuelSettleTests, WinnerTakesThePot)
{
  auto game = FightToTheDeath ();
  ASSERT_TRUE (game.IsGameOver ());
  const int winner = game.GetDuelWinner ();
  ASSERT_GE (winner, 0);

  const char* names[] = {"alice", "bob"};
  const std::string winnerName = names[winner];
  const std::string loserName = names[winner == 0 ? 1 : 0];
  const int64_t loserLevel = QueryInt (
    "SELECT `level` FROM `players` WHERE `name` = '" + loserName + "'");
  const int64_t goldBefore = Gold (winnerName);

  const std::string claims = ClaimsFor (game);
  Confirm (loserName, SettleLogHash (1, log), log.size ());
  Settle (winnerName, claims, LogJson (log));

  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "completed");

  /* The whole 60-gold pot went to the winner, and the escrow is spent.  */
  EXPECT_EQ (Gold (winnerName), goldBefore + 60);
  EXPECT_EQ (QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1"), 0);

  /* Banked as survived without ever reaching a gate.  */
  EXPECT_EQ (QueryInt (
    "SELECT `survived` FROM `visit_results` WHERE `visit_id` = 1"
    " AND `name` = '" + winnerName + "'"), 1);
  EXPECT_EQ (QueryString (
    "SELECT `duel` FROM `visit_results` WHERE `visit_id` = 1"
    " AND `name` = '" + winnerName + "'"), "won");
  EXPECT_EQ (QueryString (
    "SELECT `duel` FROM `visit_results` WHERE `visit_id` = 1"
    " AND `name` = '" + loserName + "'"), "lost");

  /* The winner gained DUEL_XP_BASE * loserLevel on top of monster XP.  */
  EXPECT_EQ (QueryInt (
    "SELECT `xp_gained` FROM `visit_results` WHERE `visit_id` = 1"
    " AND `name` = '" + winnerName + "'"),
             MoveProcessor::DUEL_XP_BASE * loserLevel);

  /* The loser took the ordinary death outcome.  */
  EXPECT_EQ (QueryInt (
    "SELECT `deaths` FROM `players` WHERE `name` = '" + loserName + "'"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT `survived` FROM `visit_results` WHERE `visit_id` = 1"
    " AND `name` = '" + loserName + "'"), 0);
}

TEST_F (DuelSettleTests, LoserKeepsNoMoreThanTheStakeAndTheDeathTax)
{
  auto game = FightToTheDeath ();
  const int winner = game.GetDuelWinner ();
  const char* names[] = {"alice", "bob"};
  const std::string winnerName = names[winner];
  const std::string loserName = names[winner == 0 ? 1 : 0];

  /* The stake already left when the duel was joined, so the death tax is
     charged on what is left, never on the escrow (spec section 5a).  */
  const int64_t loserGoldBefore = Gold (loserName);
  ASSERT_EQ (loserGoldBefore, 70);

  Confirm (loserName, SettleLogHash (1, log), log.size ());
  Settle (winnerName, ClaimsFor (game), LogJson (log));

  const int64_t earned = QueryInt (
    "SELECT `gold_gained` FROM `visit_results` WHERE `visit_id` = 1"
    " AND `name` = '" + loserName + "'");
  EXPECT_EQ (Gold (loserName), ((loserGoldBefore + earned) * 75) / 100);
}

TEST_F (DuelSettleTests, ClaimingTheWrongWinnerIsRejected)
{
  auto game = FightToTheDeath ();
  const int winner = game.GetDuelWinner ();
  const char* names[] = {"alice", "bob"};
  const std::string winnerName = names[winner];
  const std::string loserName = names[winner == 0 ? 1 : 0];

  /* Swap the duel outcomes in the claims and leave everything else
     alone.  The GSP recomputes the winner from the replay.  */
  std::string claims = ClaimsFor (game);
  const size_t first = claims.find (R"("duel": ")");
  ASSERT_NE (first, std::string::npos);
  const size_t second = claims.find (R"("duel": ")", first + 1);
  ASSERT_NE (second, std::string::npos);
  const bool firstWon = claims.compare (first + 9, 3, "won") == 0;
  claims = claims.substr (0, first) + R"("duel": ")"
      + (firstWon ? "lost" : "won") + R"("})"
      + claims.substr (claims.find ('}', first) + 1);

  Confirm (loserName, SettleLogHash (1, log), log.size ());
  Settle (winnerName, claims, LogJson (log));

  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "active");
  EXPECT_EQ (QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1"), 60);
}

TEST_F (DuelSettleTests, UndecidedDuelCannotBeSettled)
{
  auto game = BuildDuel ();
  log.clear ();

  /* Three rounds of waits: nobody has won, so there is nothing to
     settle and the pot stays in escrow.  */
  for (int r = 0; r < 3; r++)
    {
      const int t = game.GetRoundIndex ();
      for (int i = 0; i < 2; i++)
        {
          const auto c = CommitAction (
              DuelCommitHash (1, t, i, WaitAction (), Salt (t * 2 + i)));
          ASSERT_TRUE (game.ProcessAction (i, c));
          log.push_back ({i, c});
        }
      for (int i = 0; i < 2; i++)
        {
          const auto rv = RevealAction (Salt (t * 2 + i));
          ASSERT_TRUE (game.ProcessAction (i, rv));
          log.push_back ({i, rv});
        }
      for (int i = 0; i < 2; i++)
        {
          ASSERT_TRUE (game.ProcessAction (i, WaitAction ()));
          log.push_back ({i, WaitAction ()});
        }
    }
  ASSERT_EQ (game.GetDuelWinner (), -1);

  const std::string claims = R"([
    {"p": "alice", "survived": false, "xp": 0, "gold": 0, "kills": 0,
     "duel": "lost"},
    {"p": "bob", "survived": false, "xp": 0, "gold": 0, "kills": 0,
     "duel": "lost"}])";
  Confirm ("bob", SettleLogHash (1, log), log.size ());
  Settle ("alice", claims, LogJson (log));

  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "active");
  EXPECT_EQ (QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1"), 60);
}

TEST_F (DuelSettleTests, StallerLosesThroughAbandonment)
{
  /* Bob stops revealing after two rounds.  Alice waits out the window and
     settles from his last checkpoint: he is absent, so he loses and Alice
     takes the pot without ever landing a blow (spec section 7).  */
  auto game = BuildDuel ();
  log.clear ();
  for (int r = 0; r < 2; r++)
    {
      const int t = game.GetRoundIndex ();
      for (int i = 0; i < 2; i++)
        {
          const auto c = CommitAction (
              DuelCommitHash (1, t, i, WaitAction (), Salt (t * 2 + i)));
          ASSERT_TRUE (game.ProcessAction (i, c));
          log.push_back ({i, c});
        }
      for (int i = 0; i < 2; i++)
        {
          const auto rv = RevealAction (Salt (t * 2 + i));
          ASSERT_TRUE (game.ProcessAction (i, rv));
          log.push_back ({i, rv});
        }
      for (int i = 0; i < 2; i++)
        {
          ASSERT_TRUE (game.ProcessAction (i, WaitAction ()));
          log.push_back ({i, WaitAction ()});
        }
    }

  const int64_t aliceBefore = Gold ("alice");
  const int64_t bobLevel = QueryInt (
    "SELECT `level` FROM `players` WHERE `name` = 'bob'");

  Confirm ("bob", SettleLogHash (1, log), log.size (), 400);

  const std::string claims = R"([
    {"p": "alice", "survived": true, "xp": )"
    + std::to_string (MoveProcessor::DUEL_XP_BASE * bobLevel)
    + R"(, "gold": 60, "kills": 0, "duel": "won"},
    {"p": "bob", "survived": false, "xp": 0, "gold": 0, "kills": 0,
     "duel": "lost"}])";

  /* Too early: the checkpoint is still fresh, so bob might just be slow.  */
  Settle ("alice", claims, LogJson (log), 405, log.size ());
  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "active");

  /* Past the window, the stall is indistinguishable from vanishing.  */
  Settle ("alice", claims, LogJson (log),
          400 + MoveProcessor::ABANDON_WINDOW_BLOCKS, log.size ());

  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "completed");
  EXPECT_EQ (Gold ("alice"), aliceBefore + 60);
  EXPECT_EQ (QueryString (
    "SELECT `duel` FROM `visit_results` WHERE `visit_id` = 1"
    " AND `name` = 'bob'"), "lost");
  EXPECT_EQ (QueryInt (
    "SELECT `deaths` FROM `players` WHERE `name` = 'bob'"), 1);
}

/**
 * No side door out of a duel with gold in it.  A duellist is in an active
 * visit but NOT in a channel, so every solo escape route is already shut
 * by the existing guards; these lock that shut for duels specifically,
 * because a duellist who could walk away mid-fight would be walking away
 * from a stake.
 */
TEST_F (DuelSettleTests, NoSoloEscapeFromADuel)
{
  const int64_t goldBefore = Gold ("bob");

  /* Opening a private run instead of fighting.  */
  ProcessMove ("bob", R"({"ec": {"x": 1, "y": 0}})", 350);
  EXPECT_EQ (QueryInt ("SELECT COUNT(*) FROM `visits`"), 1);
  EXPECT_EQ (QueryInt (
    "SELECT `in_channel` FROM `players` WHERE `name` = 'bob'"), 0);

  /* Walking out through a gate, with or without claiming a transit.  */
  ProcessMove ("bob", R"({"gw": {"dir": "east", "transit": true}})", 351);
  ProcessMove ("bob", R"({"gw": {"dir": "east"}})", 352);
  EXPECT_EQ (PlayerSegment ("bob"), SegmentKey (0, 0));

  /* Settling the duel as though it were a solo run: `xc` is the
     initiator's move and needs a channel, which a duellist does not
     have.  */
  ProcessMove ("alice", R"({"xc": {"id": 1, "results": {"survived": true},
                                   "actions": []}})", 353);
  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "active");

  /* The pot is untouched and nobody got their stake back the easy way.  */
  EXPECT_EQ (QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1"), 60);
  EXPECT_EQ (Gold ("bob"), goldBefore);
}

TEST_F (DuelSettleTests, AbandonmentSettleCannotCarryASoloSuffix)
{
  /* An absent duellist has already lost, so there is nothing to play out
     alone: a suffix after the checkpoint is refused outright.  */
  auto game = BuildDuel ();
  log.clear ();
  const int t = game.GetRoundIndex ();
  for (int i = 0; i < 2; i++)
    {
      const auto c = CommitAction (
          DuelCommitHash (1, t, i, WaitAction (), Salt (i)));
      ASSERT_TRUE (game.ProcessAction (i, c));
      log.push_back ({i, c});
    }
  for (int i = 0; i < 2; i++)
    {
      const auto rv = RevealAction (Salt (i));
      ASSERT_TRUE (game.ProcessAction (i, rv));
      log.push_back ({i, rv});
    }
  for (int i = 0; i < 2; i++)
    {
      ASSERT_TRUE (game.ProcessAction (i, WaitAction ()));
      log.push_back ({i, WaitAction ()});
    }

  auto withSuffix = log;
  withSuffix.push_back ({0, CommitAction (std::string (64, 'a'))});

  Confirm ("bob", SettleLogHash (1, log), log.size (), 400);
  Settle ("alice", R"([
    {"p": "alice", "survived": true, "xp": 0, "gold": 60, "kills": 0,
     "duel": "won"},
    {"p": "bob", "survived": false, "xp": 0, "gold": 0, "kills": 0,
     "duel": "lost"}])",
          LogJson (withSuffix),
          400 + MoveProcessor::ABANDON_WINDOW_BLOCKS, log.size ());

  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "active");
  EXPECT_EQ (QueryInt ("SELECT `pot` FROM `visits` WHERE `id` = 1"), 60);
}

/* ************************************************************************ */

/**
 * The survival heal, scaled by how much of the segment the run cleared
 * (checklist item 21).  Pure integer math on a formula every node has to
 * agree on, so it is worth pinning the curve rather than only its ends.
 */
TEST (SurvivalHealTests, ScalesWithClearance)
{
  const int64_t full = MoveProcessor::SURVIVAL_HEAL_PERCENT;

  /* Nothing cleared pays nothing: stepping straight back out of the gate
     you came in by is no longer a heal button.  */
  EXPECT_EQ (SurvivalHealPercent (0, 12), 0);

  /* Three quarters pays the full heal, and so does anything above it.  */
  EXPECT_EQ (SurvivalHealPercent (9, 12), full);
  EXPECT_EQ (SurvivalHealPercent (10, 12), full);
  EXPECT_EQ (SurvivalHealPercent (12, 12), full);

  /* Below it, a smooth scale rather than a cliff.  Half the monsters is
     two thirds of the way to the three-quarter threshold, so two thirds
     of the heal.  */
  EXPECT_EQ (SurvivalHealPercent (6, 12), full * 2 / 3);
  EXPECT_EQ (SurvivalHealPercent (3, 12), full / 3);

  /* Monotonic: one more kill never pays less.  */
  for (int k = 0; k < 12; k++)
    EXPECT_LE (SurvivalHealPercent (k, 12), SurvivalHealPercent (k + 1, 12));

  /* A visit the spawn cull emptied has nothing to fight, so it counts as
     cleared rather than punishing the player for it.  */
  EXPECT_EQ (SurvivalHealPercent (0, 0), full);
}

TEST_F (DuelSettleTests, DuelWinTakesNoSurvivalHeal)
{
  auto game = FightToTheDeath ();
  const int winner = game.GetDuelWinner ();
  const char* names[] = {"alice", "bob"};
  const std::string winnerName = names[winner];
  const std::string loserName = names[winner == 0 ? 1 : 0];

  Confirm (loserName, SettleLogHash (1, log), log.size ());
  Settle (winnerName, ClaimsFor (game), LogJson (log));
  ASSERT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "completed");

  /* Banked at exactly the HP the replay left them on: the heal is
     exploration sustain for a surviving gate-walk, and a duel winner never
     walks through a gate (pvp spec section 5).  */
  const int64_t replayHp = QueryInt (
    "SELECT `hp_remaining` FROM `visit_results` WHERE `visit_id` = 1"
    " AND `name` = '" + winnerName + "'");
  EXPECT_EQ (QueryInt (
    "SELECT `hp` FROM `players` WHERE `name` = '" + winnerName + "'"),
             replayHp);
}

/* ************************************************************************ */

/**
 * Settlement of a fog duel (SPEC_psi_fog_duels.md section 6): the same
 * `sc`/`s` moves over a log in exactly the 4a format, replayed in fog mode
 * because the visit row says so.  The GSP never sees a PSI flight; what it
 * checks is the outcome the committed actions produce under the hidden
 * round rules.
 */
class FogSettleTests : public DuelSettleTests
{

protected:

  bool Fog () const override { return true; }

  /** The first step of a shortest walk from participant i to the other,
      found over the terrain alone.  The test sees both positions; the
      duellists would not, which is the point of the fog, but a driver
      that brings them together is all these tests need.  */
  static Action StepToward (const DungeonGame& game, const int i)
  {
    const int sx = game.GetPlayerX (i), sy = game.GetPlayerY (i);
    const int tx = game.GetPlayerX (1 - i), ty = game.GetPlayerY (1 - i);
    if (sx == tx && sy == ty)
      return WaitAction ();

    /* Breadth-first from the target, so each tile knows its distance to
       it and the walker just steps downhill.  */
    std::vector<int> dist (Dungeon::WIDTH * Dungeon::HEIGHT, -1);
    std::vector<std::pair<int, int>> queue = {{tx, ty}};
    dist[ty * Dungeon::WIDTH + tx] = 0;
    for (size_t head = 0; head < queue.size (); head++)
      {
        const auto [x, y] = queue[head];
        for (int dy = -1; dy <= 1; dy++)
          for (int dx = -1; dx <= 1; dx++)
            {
              const int nx = x + dx, ny = y + dy;
              if (nx < 0 || nx >= Dungeon::WIDTH
                  || ny < 0 || ny >= Dungeon::HEIGHT)
                continue;
              if (game.GetDungeon ().GetTile (nx, ny) == Tile::Wall)
                continue;
              if (dist[ny * Dungeon::WIDTH + nx] != -1)
                continue;
              dist[ny * Dungeon::WIDTH + nx]
                  = dist[y * Dungeon::WIDTH + x] + 1;
              queue.emplace_back (nx, ny);
            }
      }

    const int here = dist[sy * Dungeon::WIDTH + sx];
    for (int dy = -1; dy <= 1; dy++)
      for (int dx = -1; dx <= 1; dx++)
        {
          const int nx = sx + dx, ny = sy + dy;
          if (nx < 0 || nx >= Dungeon::WIDTH
              || ny < 0 || ny >= Dungeon::HEIGHT)
            continue;
          const int d = dist[ny * Dungeon::WIDTH + nx];
          if (d != -1 && d < here)
            return MoveAction (dx, dy);
        }
    return WaitAction ();
  }

  /** Plays one full round (commit, reveal, act) and logs it.  */
  void PlayRound (DungeonGame& game, const Action& a0, const Action& a1)
  {
    const int t = game.GetRoundIndex ();
    const Action acts[2] = {a0, a1};
    for (int i = 0; i < 2; i++)
      {
        const auto c = CommitAction (
            DuelCommitHash (1, t, i, acts[i], Salt (t * 2 + i)));
        ASSERT_TRUE (game.ProcessAction (i, c));
        log.push_back ({i, c});
      }
    for (int i = 0; i < 2; i++)
      {
        const auto rv = RevealAction (Salt (t * 2 + i));
        ASSERT_TRUE (game.ProcessAction (i, rv));
        log.push_back ({i, rv});
      }
    for (int i = 0; i < 2; i++)
      {
        if (game.IsGameOver () || !game.IsPlayerActive (i))
          continue;
        ASSERT_TRUE (game.ProcessAction (i, acts[i]));
        log.push_back ({i, acts[i]});
      }
  }

};

TEST_F (FogSettleTests, TheVisitRowDecidesTheReplayMode)
{
  EXPECT_EQ (QueryInt ("SELECT `fog` FROM `visits` WHERE `id` = 1"), 1);
  const auto game = BuildDuel ();
  EXPECT_TRUE (game.IsFog ());
  EXPECT_EQ (game.GetMonsterCount (), 0);
  /* Both came in through the same gate and still start out of sight.  */
  EXPECT_TRUE (game.IsRoundHidden ());
}

TEST_F (FogSettleTests, FoughtOutFogDuelSettles)
{
  /* They hunt each other down through hidden rounds, meet, and fight it
     out in the open.  */
  auto game = BuildDuel ();
  log.clear ();
  int hidden = 0, open = 0;
  for (int r = 0; r < 300 && !game.IsGameOver (); r++)
    {
      if (game.IsRoundHidden ())
        hidden++;
      else
        open++;
      PlayRound (game, StepToward (game, 0), StepToward (game, 1));
    }
  ASSERT_TRUE (game.IsGameOver ());
  ASSERT_GT (hidden, 0);
  ASSERT_GT (open, 0);

  const int winner = game.GetDuelWinner ();
  ASSERT_GE (winner, 0);
  const char* names[] = {"alice", "bob"};
  const std::string winnerName = names[winner];
  const std::string loserName = names[1 - winner];
  const int64_t goldBefore = Gold (winnerName);

  Confirm (loserName, SettleLogHash (1, log), log.size ());
  Settle (winnerName, ClaimsFor (game), LogJson (log));

  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "completed");
  EXPECT_EQ (Gold (winnerName), goldBefore + 60);
  EXPECT_EQ (QueryString (
    "SELECT `duel` FROM `visit_results` WHERE `visit_id` = 1"
    " AND `name` = '" + loserName + "'"), "lost");
  EXPECT_EQ (QueryInt (
    "SELECT `deaths` FROM `players` WHERE `name` = '" + loserName + "'"), 1);
}

TEST_F (FogSettleTests, WrongWinnerOfAFogDuelIsRejected)
{
  /* A client that replayed the log as a 4a duel (monsters in the arena,
     canonical order in every round) reaches a different run.  Whatever it
     claims from that, the GSP replays in fog mode and compares.  Here the
     honest fog outcome is claimed for the WRONG winner, the one thing a
     cheat would want.  */
  auto game = BuildDuel ();
  log.clear ();
  for (int r = 0; r < 300 && !game.IsGameOver (); r++)
    PlayRound (game, StepToward (game, 0), StepToward (game, 1));
  ASSERT_TRUE (game.IsGameOver ());

  const int winner = game.GetDuelWinner ();
  const char* names[] = {"alice", "bob"};
  const std::string loserName = names[1 - winner];
  const int64_t loserGold = Gold (loserName);

  std::string claims = ClaimsFor (game);
  const auto swap = [&claims] (const std::string& a, const std::string& b)
    {
      const std::string tmp = "\x01";
      for (const auto& [from, to]
             : std::vector<std::pair<std::string, std::string>> {
                 {a, tmp}, {b, a}, {tmp, b}})
        for (size_t pos = 0; (pos = claims.find (from, pos))
                               != std::string::npos; pos += to.size ())
          claims.replace (pos, from.size (), to);
    };
  swap (R"("alice")", R"("bob")");

  Confirm (names[winner], SettleLogHash (1, log), log.size ());
  Settle (loserName, claims, LogJson (log));
  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "active");
  EXPECT_EQ (Gold (loserName), loserGold);
}

TEST_F (FogSettleTests, ConcessionFromAHiddenRoundSettles)
{
  /* Alice steps back onto the gate she came in by and leaves, without
     either of them ever having seen the other.  A gate exit is a
     concession in a duel, hidden round or not.  */
  auto game = BuildDuel ();
  log.clear ();
  ASSERT_TRUE (game.IsRoundHidden ());
  const std::string entry = QueryString (
    "SELECT `entry_direction` FROM `visit_participants`"
    " WHERE `visit_id` = 1 AND `name` = 'alice'");
  const int gx = entry == "east" ? 1 : (entry == "west" ? -1 : 0);
  const int gy = entry == "south" ? 1 : (entry == "north" ? -1 : 0);
  PlayRound (game, MoveAction (gx, gy), WaitAction ());
  ASSERT_TRUE (game.IsRoundHidden ());
  ASSERT_EQ (game.GetDungeon ().GetTile (game.GetPlayerX (0),
                                          game.GetPlayerY (0)),
             Tile::Gate);
  Action gate;
  gate.type = Action::Type::EnterGate;
  Action travel;
  travel.type = Action::Type::Travel;
  travel.dx = -1;
  PlayRound (game, gate, travel);
  ASSERT_TRUE (game.IsGameOver ());
  ASSERT_EQ (game.GetDuelWinner (), 1);

  const int64_t bobBefore = Gold ("bob");
  Confirm ("alice", SettleLogHash (1, log), log.size ());
  Settle ("bob", ClaimsFor (game), LogJson (log));

  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "completed");
  EXPECT_EQ (Gold ("bob"), bobBefore + 60);
  EXPECT_EQ (QueryString (
    "SELECT `duel` FROM `visit_results` WHERE `visit_id` = 1"
    " AND `name` = 'alice'"), "lost");
}

TEST_F (FogSettleTests, AbandonedDuringAHiddenStretchSettlesFromTheLastOpening)
{
  /* Nothing has been opened yet: the duel started hidden and bob went
     silent in it.  The only prefix either side holds is the empty one
     that activation recorded, so alice settles from there once the
     window has passed, and the absent duellist loses (spec section 7).  */
  const auto game = BuildDuel ();
  ASSERT_TRUE (game.IsRoundHidden ());
  log.clear ();

  const int64_t aliceBefore = Gold ("alice");
  const int64_t bobLevel = QueryInt (
    "SELECT `level` FROM `players` WHERE `name` = 'bob'");
  const std::string claims = R"([
    {"p": "alice", "survived": true, "xp": )"
    + std::to_string (MoveProcessor::DUEL_XP_BASE * bobLevel)
    + R"(, "gold": 60, "kills": 0, "duel": "won"},
    {"p": "bob", "survived": false, "xp": 0, "gold": 0, "kills": 0,
     "duel": "lost"}])";

  Settle ("alice", claims, "[]", 305, 0);
  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "active");

  Settle ("alice", claims, "[]",
          301 + MoveProcessor::ABANDON_WINDOW_BLOCKS, 0);
  EXPECT_EQ (QueryString ("SELECT `status` FROM `visits` WHERE `id` = 1"),
             "completed");
  EXPECT_EQ (Gold ("alice"), aliceBefore + 60);
  EXPECT_EQ (QueryString (
    "SELECT `duel` FROM `visit_results` WHERE `visit_id` = 1"
    " AND `name` = 'bob'"), "lost");
}

} // anonymous namespace
} // namespace rog
