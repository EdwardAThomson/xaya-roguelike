/**
 * Interactive dungeon play binary.  Communicates via JSON on stdin/stdout.
 *
 * Usage: roguelike-play seed depth hp maxhp [level str dex con int eqAtk eqDef potions runSalt]
 *
 * Each turn:
 *   1. Prints game state as JSON to stdout (one line)
 *   2. Reads an action as JSON from stdin (one line)
 *   3. Processes the action and repeats
 *
 * Action format:
 *   {"action": "move", "dx": 1, "dy": 0}
 *   {"action": "travel", "dx": 1, "dy": 0}
 *   {"action": "wait"}
 *   {"action": "pickup"}
 *   {"action": "use", "item": "health_potion"}
 *   {"action": "gate"}
 *
 * Solve mode (non-interactive winning-proof generator for tests/tooling):
 *   roguelike-play --solve seed depth hp maxhp [level str dex con int eqAtk eqDef potions runSalt]
 *
 * Drives the deterministic dungeon AI (PlayToGate) to a gate and prints a
 * single JSON line with the claimed results and the full action proof:
 *   {"survived":true,"xp":..,"gold":..,"kills":..,"hp_remaining":..,
 *    "actions":[{"type":"move","dx":1,"dy":0}, ...]}
 * Exit code 0 if a gate was reached (survived), 1 otherwise.  The action
 * log replays byte-for-byte through the GSP (DungeonGame::Replay).
 * The JSON form takes `run_salt`: pass the visit's (from getvisitinfo),
 * or the proof is of a run the GSP will not replay (ENGINE_BATCH item 19).
 *
 * Duel mode (fought-out duel generator for the devnet tests):
 *   roguelike-play --duel '<json spec>'
 *
 * Fights a duel to the end with a scripted mutual-attack policy, running
 * the full commit / reveal / apply round protocol, and prints one JSON line
 * with the merged log (commit and reveal entries included), its settle
 * hash and the per-participant numbers settlement verifies.  See RunDuel.
 */

#include "dungeongame.hpp"
#include "chests.hpp"
#include "dungeonai.hpp"
#include "dungeon.hpp"
#include "combat.hpp"
#include "hash.hpp"
#include "items.hpp"
#include "moveprocessor.hpp"

#include <json/json.h>

#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace
{

Json::Value
GameStateToJson (const rog::DungeonGame& game)
{
  Json::Value state (Json::objectValue);
  state["turn"] = game.GetTurnCount ();
  state["player_x"] = game.GetPlayerX ();
  state["player_y"] = game.GetPlayerY ();
  state["hp"] = game.GetPlayerHp ();
  state["max_hp"] = game.GetPlayerMaxHp ();
  state["game_over"] = game.IsGameOver ();
  state["survived"] = game.HasSurvived ();
  state["exit_gate"] = game.GetExitGate ();
  state["kills"] = game.GetTotalKills ();
  state["xp"] = game.GetTotalXp ();
  state["gold"] = game.GetTotalGold ();
  state["depth"] = game.GetDepth ();

  /* Loot.  */
  Json::Value lootJson (Json::arrayValue);
  for (const auto& l : game.GetLoot ())
    {
      Json::Value lj (Json::objectValue);
      lj["item"] = l.itemId;
      lj["qty"] = l.quantity;
      lootJson.append (lj);
    }
  state["loot"] = lootJson;

  /* Monsters (alive only).  */
  Json::Value monstersJson (Json::arrayValue);
  for (const auto& m : game.GetMonsters ())
    if (m.alive)
      {
        Json::Value mj (Json::objectValue);
        mj["name"] = m.name;
        mj["x"] = m.x;
        mj["y"] = m.y;
        mj["hp"] = m.hp;
        mj["max_hp"] = m.maxHp;
        mj["attack"] = m.attack;
        mj["symbol"] = m.symbol;
        monstersJson.append (mj);
      }
  state["monsters"] = monstersJson;

  /* Ground items.  */
  Json::Value itemsJson (Json::arrayValue);
  for (const auto& gi : game.GetGroundItems ())
    {
      Json::Value ij (Json::objectValue);
      ij["item"] = gi.itemId;
      ij["x"] = gi.x;
      ij["y"] = gi.y;
      ij["qty"] = gi.quantity;
      itemsJson.append (ij);
    }
  state["ground_items"] = itemsJson;

  /* Gates.  */
  Json::Value gatesJson (Json::arrayValue);
  for (const auto& g : game.GetDungeon ().GetGates ())
    {
      Json::Value gj (Json::objectValue);
      gj["dir"] = g.direction;
      gj["x"] = g.x;
      gj["y"] = g.y;
      gatesJson.append (gj);
    }
  state["gates"] = gatesJson;

  /* ASCII map (visible area around player).  */
  const int px = game.GetPlayerX ();
  const int py = game.GetPlayerY ();
  const int radius = 12;
  int minX = std::max (0, px - radius);
  int maxX = std::min (rog::Dungeon::WIDTH - 1, px + radius);
  int minY = std::max (0, py - radius);
  int maxY = std::min (rog::Dungeon::HEIGHT - 1, py + radius);

  /* Always output full map — BFS pathfinding needs the whole grid.  */
  minX = 0;
  maxX = rog::Dungeon::WIDTH - 1;
  minY = 0;
  maxY = rog::Dungeon::HEIGHT - 1;

  std::string map;
  for (int y = minY; y <= maxY; y++)
    {
      for (int x = minX; x <= maxX; x++)
        {
          if (x == px && y == py)
            {
              map += '@';
              continue;
            }

          bool drawn = false;
          for (const auto& m : game.GetMonsters ())
            if (m.alive && m.x == x && m.y == y)
              {
                map += m.symbol[0];
                drawn = true;
                break;
              }
          if (drawn)
            continue;

          for (const auto& gi : game.GetGroundItems ())
            if (gi.x == x && gi.y == y)
              {
                map += '!';
                drawn = true;
                break;
              }
          if (drawn)
            continue;

          const auto t = game.GetDungeon ().GetTile (x, y);
          switch (t)
            {
              case rog::Tile::Wall: map += '#'; break;
              case rog::Tile::Floor: map += '.'; break;
              case rog::Tile::Gate: map += '+'; break;
            }
        }
      map += '\n';
    }
  state["map"] = map;
  state["map_origin_x"] = minX;
  state["map_origin_y"] = minY;

  return state;
}

rog::Action
ParseAction (const Json::Value& input)
{
  rog::Action action;
  const std::string type = input["action"].asString ();

  if (type == "move")
    {
      action.type = rog::Action::Type::Move;
      action.dx = input["dx"].asInt ();
      action.dy = input["dy"].asInt ();
    }
  else if (type == "travel")
    {
      action.type = rog::Action::Type::Travel;
      action.dx = input["dx"].asInt ();
      action.dy = input["dy"].asInt ();
    }
  else if (type == "wait")
    action.type = rog::Action::Type::Wait;
  else if (type == "pickup")
    action.type = rog::Action::Type::Pickup;
  else if (type == "use")
    {
      action.type = rog::Action::Type::UseItem;
      action.itemId = input["item"].asString ();
    }
  else if (type == "gate")
    action.type = rog::Action::Type::EnterGate;
  else
    {
      /* Default to wait for unknown actions.  */
      action.type = rog::Action::Type::Wait;
    }

  return action;
}

} // anonymous namespace

namespace
{

/**
 * Parses the positional game arguments (seed depth hp maxhp [stats...
 * potions runSalt]) starting at argv[base].  Shared by interactive and
 * solve modes.
 */
void
ParseGameArgs (int argc, char** argv, int base, std::string& seed,
               int& depth, int& hp, int& maxHp, rog::PlayerStats& stats,
               rog::DungeonGame::PotionList& potions,
               std::string* runSalt = nullptr)
{
  seed  = argc > base + 0 ? argv[base + 0] : "default_seed";
  depth = argc > base + 1 ? std::atoi (argv[base + 1]) : 1;
  hp    = argc > base + 2 ? std::atoi (argv[base + 2]) : 100;
  maxHp = argc > base + 3 ? std::atoi (argv[base + 3]) : 100;

  stats.level        = argc > base + 4  ? std::atoi (argv[base + 4])  : 1;
  stats.strength     = argc > base + 5  ? std::atoi (argv[base + 5])  : 10;
  stats.dexterity    = argc > base + 6  ? std::atoi (argv[base + 6])  : 10;
  stats.constitution = argc > base + 7  ? std::atoi (argv[base + 7])  : 10;
  stats.intelligence = argc > base + 8  ? std::atoi (argv[base + 8])  : 10;
  stats.equipAttack  = argc > base + 9  ? std::atoi (argv[base + 9])  : 5;
  stats.equipDefense = argc > base + 10 ? std::atoi (argv[base + 10]) : 2;

  const int numPotions = argc > base + 11 ? std::atoi (argv[base + 11]) : 3;
  if (numPotions > 0)
    potions.push_back ({"health_potion", numPotions});

  if (runSalt != nullptr)
    *runSalt = argc > base + 12 ? argv[base + 12] : "";
}

/** Reads the "stats" object both JSON spec forms share.  */
rog::PlayerStats
ParseStatsJson (const Json::Value& s)
{
  rog::PlayerStats stats;
  stats.level        = s.get ("level", 1).asInt ();
  stats.strength     = s.get ("strength", 10).asInt ();
  stats.dexterity    = s.get ("dexterity", 10).asInt ();
  stats.constitution = s.get ("constitution", 10).asInt ();
  stats.intelligence = s.get ("intelligence", 10).asInt ();
  stats.equipAttack  = s.get ("equip_attack", 5).asInt ();
  stats.equipDefense = s.get ("equip_defense", 2).asInt ();
  return stats;
}

/**
 * Non-interactive solve mode: drive the AI to a gate and print the
 * winning proof (results + action log) as one JSON line.
 *
 * Two input forms after `--solve`:
 *   1. Positional: seed depth hp maxhp [level str dex con int eqAtk eqDef pot]
 *      (unconstrained, centre spawn — for quick manual use).
 *   2. JSON spec (a single arg starting with '{'), which also carries the
 *      segment's alignment constraints and the entry direction so the
 *      generated layout/spawn match a constrained or gate-walked run:
 *        {"seed":"..","depth":1,"hp":100,"max_hp":100,
 *         "stats":{"level":1,"strength":10,"dexterity":10,
 *                  "constitution":10,"intelligence":10,
 *                  "equip_attack":5,"equip_defense":2},
 *         "potions":3,"entry_direction":"",
 *         "constraints":[{"x":0,"y":6,"direction":"west"}]}
 *      Optional: "exit_direction" (head for that gate rather than the
 *      nearest), "collect_gold" (pick up every reachable pile of gold
 *      coins on the way) and "chest_anchor" (the visit's chest anchor,
 *      SPEC_chests.md: walk onto every chest first, unless
 *      "walk_to_chests" is false; the output then lists them under
 *      "chests" with whether each was reached).
 */
int
RunSolve (int argc, char** argv)
{
  std::string seed;
  int depth = 1, hp = 100, maxHp = 100;
  rog::PlayerStats stats;
  rog::DungeonGame::PotionList potions;
  std::vector<rog::Gate> constraints;
  std::string entryDir;
  std::string exitDir;
  bool collectGold = false;
  /* The visit's run salt (`run_salt` in getvisitinfo / active_visit).
     Without it the run is the unsalted one, which no live visit plays.  */
  std::string runSalt;
  std::string chestAnchor;
  bool walkToChests = true;

  if (argc > 2 && argv[2][0] == '{')
    {
      Json::Value spec;
      Json::CharReaderBuilder reader;
      std::istringstream iss (argv[2]);
      std::string errs;
      if (!Json::parseFromStream (reader, iss, &spec, &errs))
        {
          std::cerr << "Invalid --solve JSON: " << errs << std::endl;
          return 2;
        }

      seed  = spec.get ("seed", "default_seed").asString ();
      depth = spec.get ("depth", 1).asInt ();
      hp    = spec.get ("hp", 100).asInt ();
      maxHp = spec.get ("max_hp", 100).asInt ();
      entryDir = spec.get ("entry_direction", "").asString ();
      exitDir = spec.get ("exit_direction", "").asString ();
      collectGold = spec.get ("collect_gold", false).asBool ();
      runSalt = spec.get ("run_salt", "").asString ();
      chestAnchor = spec.get ("chest_anchor", "").asString ();
      walkToChests = spec.get ("walk_to_chests", true).asBool ();

      stats = ParseStatsJson (spec["stats"]);

      const int numPotions = spec.get ("potions", 3).asInt ();
      if (numPotions > 0)
        potions.push_back ({"health_potion", numPotions});

      for (const auto& g : spec["constraints"])
        {
          rog::Gate gate;
          gate.x = g.get ("x", 0).asInt ();
          gate.y = g.get ("y", 0).asInt ();
          gate.direction = g.get ("direction", "").asString ();
          constraints.push_back (gate);
        }
    }
  else
    ParseGameArgs (argc, argv, 2, seed, depth, hp, maxHp, stats, potions,
                   &runSalt);

  std::vector<rog::Chest> chests;
  std::vector<std::pair<int, int>> waypoints;
  if (!chestAnchor.empty ())
    {
      const auto map = constraints.empty ()
          ? rog::Dungeon::Generate (seed, depth)
          : rog::Dungeon::Generate (seed, depth, constraints);
      chests = rog::ChestLayout (map, chestAnchor, entryDir, depth);
      if (walkToChests)
        for (const auto& c : chests)
          waypoints.emplace_back (c.x, c.y);
    }

  const auto game = rog::PlayToGate (seed, depth, stats, hp, maxHp, potions,
                                     constraints, entryDir, exitDir,
                                     collectGold, runSalt, waypoints);

  Json::Value out (Json::objectValue);
  out["survived"] = game.HasSurvived ();
  out["xp"] = static_cast<Json::Int64> (game.GetTotalXp ());
  out["gold"] = static_cast<Json::Int64> (game.GetTotalGold ());
  out["kills"] = static_cast<Json::Int64> (game.GetTotalKills ());
  out["hp_remaining"] = game.GetPlayerHp ();
  out["exit_gate"] = game.GetExitGate ();
  out["actions"] = rog::ActionLogToJson (game.GetActionLog ());
  if (!chestAnchor.empty ())
    {
      Json::Value arr (Json::arrayValue);
      for (const auto& c : chests)
        {
          Json::Value cj (Json::objectValue);
          cj["i"] = c.index;
          cj["x"] = c.x;
          cj["y"] = c.y;
          cj["item"] = c.itemId;
          cj["reached"] = game.HasVisited (0, c.x, c.y);
          arr.append (cj);
        }
      out["chests"] = arr;
    }

  Json::StreamWriterBuilder writer;
  writer["indentation"] = "";
  std::cout << Json::writeString (writer, out) << std::endl;

  return game.HasSurvived () ? 0 : 1;
}

/**
 * Non-interactive duel mode: fight a duel to a decision and print the
 * settlement material as one JSON line.  The spec carries exactly what the
 * GSP's duel replay is built from (ProcessSettle), participants in
 * canonical order (names ascending):
 *
 *   {"seed":"..","depth":1,"visit_id":7,
 *    "constraints":[{"x":0,"y":6,"direction":"west"}],
 *    "salt_seed":"..",            (optional: makes the salts reproducible)
 *    "max_rounds":300,            (optional)
 *    "fog":true,                  (optional: the visit's fog flag)
 *    "policy":"travel",           (optional: "step", the default, or
 *                                  "travel")
 *    "players":[{"hp":100,"max_hp":100,"stats":{...},
 *                "potions":[{"item":"health_potion","qty":3}],
 *                "inventory":[{"rowid":1,"item_id":"short_sword",
 *                              "slot":"weapon"}],
 *                "entry_direction":"west"}, ...]}
 *
 * Policy: every round, each active participant steps toward the other
 * (BFS), which is an attack once they are adjacent -- the same mutual-bump
 * policy the backend's settle tests fight with.  The "travel" policy
 * travels (up to TRAVEL_MAX_STEPS tiles) in that same direction instead,
 * until they are adjacent and bump: a single step plays the same in an
 * open and a hidden round, but a travel is where the fog rules differ
 * (lockstep walks cut at first contact).  Salts are
 * SHA-256(salt_seed:round:participant) truncated to 16 bytes.
 *
 * Output:
 *   {"decided":true,"winner":1,"rounds":13,"hidden_rounds":0,
 *    "settle_hash":"<64 hex>",
 *    "actions":[{"i":0,"type":"commit","h":".."}, ...],
 *    "participants":[{"xp":..,"gold":..,"kills":..,"hp":..,"dead":..,
 *                     "exited":..,"pvp_damage":..}, ...]}
 *
 * `xp` and `gold` are what the replay verifies BEFORE the duel's own
 * settlement terms: the winner's claim adds the pot and DUEL_XP_BASE times
 * the loser's level, which depend on chain state this tool does not see.
 * `hidden_rounds` counts the rounds the engine played hidden (fog duel
 * rounds that began with the duellists out of sight); always 0 without fog.
 * Exit code 0 if the duel was decided, 1 otherwise.
 */
int
RunDuel (int argc, char** argv)
{
  if (argc < 3 || argv[2][0] != '{')
    {
      std::cerr << "Usage: roguelike-play --duel '<json spec>'" << std::endl;
      return 2;
    }

  Json::Value spec;
  {
    Json::CharReaderBuilder reader;
    std::istringstream iss (argv[2]);
    std::string errs;
    if (!Json::parseFromStream (reader, iss, &spec, &errs))
      {
        std::cerr << "Invalid --duel JSON: " << errs << std::endl;
        return 2;
      }
  }

  const std::string seed = spec.get ("seed", "default_seed").asString ();
  const int depth = spec.get ("depth", 1).asInt ();
  const int64_t visitId = spec.get ("visit_id", 1).asInt64 ();
  const std::string saltSeed = spec.get ("salt_seed", seed).asString ();
  const int maxRounds = spec.get ("max_rounds", 300).asInt ();
  /* A fog duel (SPEC_psi_fog_duels.md): same tool, same policy.  The
     policy reads both positions, which no real duellist could in a
     hidden round; that is fine for producing a log the GSP must accept,
     which is all this is for.  */
  const bool fog = spec.get ("fog", false).asBool ();
  const std::string runSalt = spec.get ("run_salt", "").asString ();
  const std::string policy = spec.get ("policy", "step").asString ();
  if (policy != "step" && policy != "travel")
    {
      std::cerr << "Unknown --duel policy: " << policy << std::endl;
      return 2;
    }

  std::vector<rog::Gate> constraints;
  for (const auto& g : spec["constraints"])
    {
      rog::Gate gate;
      gate.x = g.get ("x", 0).asInt ();
      gate.y = g.get ("y", 0).asInt ();
      gate.direction = g.get ("direction", "").asString ();
      constraints.push_back (gate);
    }

  std::vector<rog::DungeonGame::PlayerSetup> setups;
  for (const auto& p : spec["players"])
    {
      rog::DungeonGame::PlayerSetup s;
      s.stats = ParseStatsJson (p["stats"]);
      s.hp = p.get ("hp", 100).asInt ();
      s.maxHp = p.get ("max_hp", 100).asInt ();
      for (const auto& pot : p["potions"])
        s.potions.push_back ({pot["item"].asString (), pot["qty"].asInt ()});
      for (const auto& it : p["inventory"])
        {
          rog::EntryInventoryItem item;
          item.rowid = it["rowid"].asInt64 ();
          item.itemId = it["item_id"].asString ();
          item.slot = it["slot"].asString ();
          s.inventory.push_back (item);
        }
      s.entryDir = p.get ("entry_direction", "").asString ();
      setups.push_back (s);
    }
  if (setups.size () != 2)
    {
      std::cerr << "--duel needs exactly two players" << std::endl;
      return 2;
    }

  auto game = rog::DungeonGame::CreateDuel (seed, depth, setups, visitId,
                                            constraints, fog, runSalt);
  std::vector<rog::LoggedAction> log;
  int hiddenRounds = 0;

  auto salt = [&] (const int t, const int i)
    {
      return rog::Sha256Hex (saltSeed + ":" + std::to_string (t) + ":"
                             + std::to_string (i)).substr (0, 32);
    };

  for (int r = 0; r < maxRounds && !game.IsGameOver (); r++)
    {
      const int t = game.GetRoundIndex ();
      /* The round's mode is fixed when it begins, from where the
         duellists stand (fog spec section 2).  */
      if (game.IsRoundHidden ())
        hiddenRounds++;
      std::vector<int> actors;
      for (int i = 0; i < game.GetPlayerCount (); i++)
        if (game.IsPlayerActive (i))
          actors.push_back (i);

      std::vector<rog::Action> acts;
      for (const int i : actors)
        {
          const int other = 1 - i;
          const auto [dx, dy] = rog::BfsStepToward (
              game, game.GetPlayerX (i), game.GetPlayerY (i),
              game.GetPlayerX (other), game.GetPlayerY (other));
          const bool adjacent
              = std::abs (game.GetPlayerX (i) - game.GetPlayerX (other)) <= 1
                  && std::abs (game.GetPlayerY (i)
                               - game.GetPlayerY (other)) <= 1;
          rog::Action a;
          if (dx == 0 && dy == 0)
            a.type = rog::Action::Type::Wait;
          else
            {
              a.type = policy == "travel" && !adjacent
                  ? rog::Action::Type::Travel
                  : rog::Action::Type::Move;
              a.dx = dx;
              a.dy = dy;
            }
          acts.push_back (a);
        }

      for (size_t k = 0; k < actors.size (); k++)
        {
          rog::Action c;
          c.type = rog::Action::Type::Commit;
          c.hex = rog::DuelCommitHash (visitId, t, actors[k], acts[k],
                                       salt (t, actors[k]));
          if (!game.ProcessAction (actors[k], c))
            {
              std::cerr << "commit rejected in round " << t << std::endl;
              return 2;
            }
          log.push_back ({actors[k], c});
        }
      for (size_t k = 0; k < actors.size (); k++)
        {
          rog::Action rv;
          rv.type = rog::Action::Type::Reveal;
          rv.hex = salt (t, actors[k]);
          if (!game.ProcessAction (actors[k], rv))
            {
              std::cerr << "reveal rejected in round " << t << std::endl;
              return 2;
            }
          log.push_back ({actors[k], rv});
        }
      for (size_t k = 0; k < actors.size (); k++)
        {
          /* Nobody acts once the duel is decided, nor a participant killed
             earlier in this round (spec section 2).  */
          if (game.IsGameOver () || !game.IsPlayerActive (actors[k]))
            continue;
          if (!game.ProcessAction (actors[k], acts[k]))
            {
              std::cerr << "action rejected in round " << t << std::endl;
              return 2;
            }
          log.push_back ({actors[k], acts[k]});
        }
    }

  /* The GSP settles from the log alone, so make sure it lands where the
     live run did before handing it out.  */
  const auto replay = rog::DungeonGame::ReplayDuel (seed, depth, setups,
                                                    visitId, log, constraints,
                                                    fog, runSalt);
  if (replay.GetMergedLog ().size () != log.size ()
        || replay.GetDuelWinner () != game.GetDuelWinner ())
    {
      std::cerr << "duel log does not replay to the live outcome" << std::endl;
      return 2;
    }

  std::vector<int64_t> damages;
  for (int i = 0; i < game.GetPlayerCount (); i++)
    damages.push_back (game.GetDamageDealt (i));
  const auto xpShares = rog::SplitPool (game.GetXpPool (), damages);
  const auto goldShares = rog::SplitPool (game.GetKillGoldPool (), damages);

  Json::Value out (Json::objectValue);
  const bool decided = game.IsGameOver () && game.GetDuelWinner () >= 0;
  out["decided"] = decided;
  out["winner"] = game.GetDuelWinner ();
  out["rounds"] = game.GetRoundIndex ();
  out["hidden_rounds"] = hiddenRounds;
  out["settle_hash"] = rog::SettleLogHash (visitId, log);
  out["actions"] = rog::MergedLogToJson (log);

  Json::Value parts (Json::arrayValue);
  for (int i = 0; i < game.GetPlayerCount (); i++)
    {
      Json::Value p (Json::objectValue);
      p["xp"] = static_cast<Json::Int64> (xpShares[i]);
      p["gold"] = static_cast<Json::Int64> (game.GetTotalGold (i)
                                            + goldShares[i]);
      p["kills"] = game.GetTotalKills (i);
      p["hp"] = game.GetPlayerHp (i);
      p["dead"] = game.IsPlayerDead (i);
      p["exited"] = game.HasPlayerExited (i);
      p["pvp_damage"] = game.GetPvpDamage (i);
      parts.append (p);
    }
  out["participants"] = parts;

  Json::StreamWriterBuilder writer;
  writer["indentation"] = "";
  std::cout << Json::writeString (writer, out) << std::endl;

  return decided ? 0 : 1;
}

} // anonymous namespace

int
main (int argc, char** argv)
{
  if (argc > 1 && std::string (argv[1]) == "--solve")
    return RunSolve (argc, argv);
  if (argc > 1 && std::string (argv[1]) == "--duel")
    return RunDuel (argc, argv);

  std::string seed;
  int depth, hp, maxHp;
  rog::PlayerStats stats;
  rog::DungeonGame::PotionList potions;
  std::string runSalt;
  ParseGameArgs (argc, argv, 1, seed, depth, hp, maxHp, stats, potions,
                 &runSalt);

  auto game = rog::DungeonGame::Create (seed, depth, stats, hp, maxHp, potions,
                                        {}, "", {}, runSalt);

  Json::StreamWriterBuilder writer;
  writer["indentation"] = "";

  while (!game.IsGameOver ())
    {
      /* Output state.  */
      const auto state = GameStateToJson (game);
      std::cout << Json::writeString (writer, state) << std::endl;

      /* Read action.  */
      std::string line;
      if (!std::getline (std::cin, line))
        break;

      Json::Value input;
      Json::CharReaderBuilder reader;
      std::istringstream iss (line);
      std::string errs;
      if (!Json::parseFromStream (reader, iss, &input, &errs))
        {
          std::cerr << "Invalid JSON: " << errs << std::endl;
          continue;
        }

      const auto action = ParseAction (input);
      if (!game.ProcessAction (action))
        {
          Json::Value err (Json::objectValue);
          err["error"] = "Invalid action";
          std::cout << Json::writeString (writer, err) << std::endl;
        }
    }

  /* Final state.  */
  const auto finalState = GameStateToJson (game);
  std::cout << Json::writeString (writer, finalState) << std::endl;

  return game.HasSurvived () ? 0 : 1;
}
