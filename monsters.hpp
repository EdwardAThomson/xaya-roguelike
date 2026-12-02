#ifndef ROG_MONSTERS_HPP
#define ROG_MONSTERS_HPP

#include <cstdint>
#include <functional>
#include <random>
#include <string>
#include <vector>

namespace rog
{

/**
 * A monster instance in the dungeon.
 */
struct Monster
{
  std::string name;
  std::string symbol;

  int x, y;

  int hp, maxHp;
  int attack;
  int defense;
  int critChance;      /* percent (0-100) */
  int detectionRange;  /* Manhattan distance */
  int xpValue;

  bool alive;
  bool awareOfPlayer;
};

/**
 * A template for creating monsters of a given type.
 */
struct MonsterTemplate
{
  std::string name;
  std::string symbol;
  int minDepth;        /* minimum dungeon depth to appear */
  int maxHp;
  int attack;
  int defense;
  int critChance;
  int detectionRange;
  int xpValue;
};

/**
 * Returns the global monster template database.
 */
const std::vector<MonsterTemplate>& GetMonsterTemplates ();

/**
 * Creates a monster instance from a template, optionally scaled
 * by difficulty (depth).  At depth 1, stats are base values.
 * Higher depths scale HP by (1 + (depth-1)*0.4) and attack
 * by (1 + (depth-1)*0.3).
 */
Monster CreateMonster (const MonsterTemplate& tmpl, int x, int y, int depth);

/** The monster count of a solo run at this depth: 8 + depth * 2.  */
int BaseMonsterCount (int depth);

/**
 * The monster count for `seats` participants (ENGINE_BATCH item 18):
 * +50% of the base per extra seat, base * (seats + 1) / 2 in integers, so
 * one seat is exactly the base.  Sublinear per head, so a party keeps
 * part of the co-op discount without turning the segment into a crowd.
 */
int ScaledMonsterCount (int depth, int seats);

/**
 * Spawns monsters for a dungeon at the given depth.  Uses the RNG
 * for deterministic placement.  Returns the spawned monsters.
 * Count = BaseMonsterCount (depth).
 */
std::vector<Monster> SpawnMonsters (const class Dungeon& dungeon,
                                     int depth, std::mt19937& rng);

/**
 * The general form: `count` placement attempts, each drawing a template
 * and a floor tile exactly as SpawnMonsters does.  An attempt whose tile is
 * in `occupied`, or for which `blocked` (if set) says true, places
 * nothing.  SpawnMonsters is this with the base count and nothing
 * occupied or blocked, so it draws the same stream.
 */
std::vector<Monster> SpawnMonsters (
    const class Dungeon& dungeon, int depth, std::mt19937& rng, int count,
    std::vector<std::pair<int, int>> occupied,
    const std::function<bool (int, int)>& blocked);

} // namespace rog

#endif // ROG_MONSTERS_HPP
