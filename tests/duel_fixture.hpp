#ifndef ROG_TESTS_DUEL_FIXTURE_HPP
#define ROG_TESTS_DUEL_FIXTURE_HPP

/**
 * Shared scaffolding for the duel parity vectors (duel_parity_tests.cpp
 * and fog_parity_tests.cpp): the fixture row format, the driver that
 * plays pinned rounds through the commit/reveal/apply protocol exactly as
 * a client would, the two pinned duellists, and the canonical summary
 * line the frontend must reproduce byte-for-byte.
 */

#include "dungeongame.hpp"
#include "moveprocessor.hpp"

#include <gtest/gtest.h>

#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

namespace rog
{

/** Parses one canonical action body ("move 1 0", "use health_potion").  */
inline Action
ParseActionBody (const std::string& body)
{
  std::istringstream in (body);
  std::string type;
  in >> type;

  Action a;
  if (type == "move")
    {
      a.type = Action::Type::Move;
      in >> a.dx >> a.dy;
    }
  else if (type == "travel")
    {
      a.type = Action::Type::Travel;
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
  else if (type == "commit")
    {
      a.type = Action::Type::Commit;
      in >> a.hex;
    }
  else if (type == "reveal")
    {
      a.type = Action::Type::Reveal;
      in >> a.hex;
    }
  else
    ADD_FAILURE () << "bad canonical action body: " << body;
  return a;
}

/** One participant's choice for a round: what they do and the salt that
    seals it.  */
struct Choice
{
  Action action;
  std::string salt;
};

/** A round's choices, in canonical order of the round's ACTIVE
    participants (which is the order the round protocol itself runs in).  */
using Round = std::vector<Choice>;

/** Parses "move 0 -1,<salt>|use health_potion,<salt>" into one round.  */
inline Round
ParseRound (const std::string& row)
{
  Round round;
  size_t pos = 0;
  while (pos <= row.size ())
    {
      const size_t bar = row.find ('|', pos);
      const std::string entry = row.substr (
          pos, bar == std::string::npos ? std::string::npos : bar - pos);
      pos = bar == std::string::npos ? row.size () + 1 : bar + 1;
      if (entry.empty ())
        continue;

      const size_t comma = entry.rfind (',');
      if (comma == std::string::npos)
        {
          ADD_FAILURE () << "bad duel fixture row entry: " << entry;
          continue;
        }
      Choice c;
      c.action = ParseActionBody (entry.substr (0, comma));
      c.salt = entry.substr (comma + 1);
      round.push_back (c);
    }
  return round;
}

inline std::vector<Round>
ParseRounds (const std::vector<std::string>& rows)
{
  std::vector<Round> out;
  for (const auto& r : rows)
    out.push_back (ParseRound (r));
  return out;
}

/**
 * Drives a duel through the pinned rounds exactly as a client would: every
 * active participant commits, then every one reveals, then every one acts.
 * Appends the merged log it produces -- commit and reveal entries included
 * (spec section 6) -- to `log`.
 */
inline void
DriveDuel (DungeonGame& game, const int64_t visitId,
           const std::vector<Round>& rounds, std::vector<LoggedAction>& log)
{
  for (const auto& round : rounds)
    {
      if (game.IsGameOver ())
        break;

      const int t = game.GetRoundIndex ();
      std::vector<int> actors;
      for (int i = 0; i < game.GetPlayerCount (); i++)
        if (game.IsPlayerActive (i))
          actors.push_back (i);
      ASSERT_EQ (round.size (), actors.size ())
          << "fixture round " << t << " does not cover the active set";

      ASSERT_EQ (game.GetPhase (), DungeonGame::Phase::Commit);
      for (size_t k = 0; k < actors.size (); k++)
        {
          Action c;
          c.type = Action::Type::Commit;
          c.hex = DuelCommitHash (visitId, t, actors[k], round[k].action,
                                  round[k].salt);
          ASSERT_TRUE (game.ProcessAction (actors[k], c))
              << "commit rejected in round " << t;
          log.push_back ({actors[k], c});
        }

      ASSERT_EQ (game.GetPhase (), DungeonGame::Phase::Reveal);
      for (size_t k = 0; k < actors.size (); k++)
        {
          Action r;
          r.type = Action::Type::Reveal;
          r.hex = round[k].salt;
          ASSERT_TRUE (game.ProcessAction (actors[k], r))
              << "reveal rejected in round " << t;
          log.push_back ({actors[k], r});
        }

      ASSERT_EQ (game.GetPhase (), DungeonGame::Phase::Act);
      for (size_t k = 0; k < actors.size (); k++)
        {
          /* A participant killed earlier in this round's application takes
             no action, and neither does anyone once the duel is decided
             (spec section 2).  */
          if (game.IsGameOver () || !game.IsPlayerActive (actors[k]))
            continue;
          ASSERT_TRUE (game.ProcessAction (actors[k], round[k].action))
              << "action rejected in round " << t;
          log.push_back ({actors[k], round[k].action});
        }
    }
}

/* The duellists.  Deliberately unequal (level, stats, HP) so an asymmetry
   in either engine's stat handling shows up in the outcome.  */
inline std::vector<DungeonGame::PlayerSetup>
DuelFixtureSetups ()
{
  DungeonGame::PlayerSetup alice;
  alice.stats.level = 3;
  alice.stats.strength = 13;
  alice.stats.dexterity = 11;
  alice.stats.constitution = 10;
  alice.stats.intelligence = 10;
  alice.stats.equipAttack = 5;
  alice.stats.equipDefense = 2;
  alice.hp = 100;
  alice.maxHp = 100;
  alice.potions = {{"health_potion", 1}};
  alice.inventory = {
    {1, "short_sword", "weapon"},
    {2, "leather_armor", "body"},
  };
  alice.entryDir = "south";

  DungeonGame::PlayerSetup bob;
  bob.stats.level = 2;
  bob.stats.strength = 12;
  bob.stats.dexterity = 9;
  bob.stats.constitution = 11;
  bob.stats.intelligence = 9;
  bob.stats.equipAttack = 5;
  bob.stats.equipDefense = 2;
  bob.hp = 95;
  bob.maxHp = 105;
  bob.potions = {{"health_potion", 1}};
  bob.inventory = {
    {11, "short_sword", "weapon"},
    {12, "leather_armor", "body"},
  };
  bob.entryDir = "south";

  return {alice, bob};
}

inline constexpr const char* DUEL_FIXTURE_SEED = "duel-parity-1";
inline constexpr int DUEL_FIXTURE_DEPTH = 3;
inline constexpr int64_t DUEL_FIXTURE_VISIT_ID = 11;

/** The canonical summary line, diffed byte-for-byte against the frontend. */
inline std::string
DuelParityLine (const char* tag, const DungeonGame& game,
                const std::vector<LoggedAction>& log)
{
  std::vector<int64_t> damages;
  for (int i = 0; i < game.GetPlayerCount (); i++)
    damages.push_back (game.GetDamageDealt (i));
  const auto xpShares = SplitPool (game.GetXpPool (), damages);
  const auto goldShares = SplitPool (game.GetKillGoldPool (), damages);

  std::string line = tag;
  for (int i = 0; i < game.GetPlayerCount (); i++)
    {
      char buf[256];
      std::snprintf (buf, sizeof (buf),
                     " p%d[dead=%d exited=%d absent=%d xp=%lld gold=%lld"
                     " kills=%d hp=%d dmg=%d pvp=%d death=%d exit=%s]",
                     i, game.IsPlayerDead (i) ? 1 : 0,
                     game.HasPlayerExited (i) ? 1 : 0,
                     game.IsPlayerAbsent (i) ? 1 : 0,
                     static_cast<long long> (xpShares[i]),
                     static_cast<long long> (game.GetTotalGold (i)
                                             + goldShares[i]),
                     game.GetTotalKills (i), game.GetPlayerHp (i),
                     game.GetDamageDealt (i), game.GetPvpDamage (i),
                     game.GetDeathSeq (i), game.GetExitGate (i).c_str ());
      line += buf;
    }
  line += " winner=" + std::to_string (game.GetDuelWinner ());
  line += " rounds=" + std::to_string (game.GetRoundIndex ());
  line += " entries=" + std::to_string (log.size ());
  line += " hash=" + SettleLogHash (DUEL_FIXTURE_VISIT_ID, log);
  return line;
}

} // namespace rog

#endif // ROG_TESTS_DUEL_FIXTURE_HPP
