#ifndef ROG_CHESTS_HPP
#define ROG_CHESTS_HPP

#include "dungeon.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace rog
{

/**
 * Public treasure chests, layer 1 (docs/SPEC_chests.md).
 *
 * Everything here is a pure function of a participant's chest anchor and
 * the public map.  Nothing touches the session MT19937, so chests never
 * enter the replay: they are read by settlement (to pay out) and by the
 * client (to draw them).  The TypeScript twin is src/game/chests.ts in the
 * frontend, pinned by tests/chest_parity_tests.cpp.
 */

/** Least walking distance from a participant's entry point to a chest.  */
static constexpr int CHEST_MIN_DIST = 15;

/** Most chests one participant gets in one run.  */
static constexpr int CHEST_MAX = 3;

/** One chest: its index k in the participant's set, tile and contents.  */
struct Chest
{
  int index;
  int x, y;
  std::string itemId;
};

/**
 * The anchor a participant's chests derive from (spec section 2):
 * SHA256Hex("rog-chest-anchor-v1\n" visitId "\n" name "\n" txid "\n"
 * blockHash).
 */
std::string ChestAnchor (int64_t visitId, const std::string& name,
                         const std::string& txid,
                         const std::string& blockHash);

/** The first four bytes of a hex digest as a big-endian integer.  */
uint32_t HexU32 (const std::string& hex);

/** Lemire's reduction of x into [0, n): (uint64(x) * n) >> 32.  */
uint32_t LemireReduce (uint32_t x, uint32_t n);

/**
 * The item a chest digest maps to at a depth (spec section 4): weapons,
 * armour and accessories worth at most 50 + 25 * depth, plus the greater
 * health potion, each weighted by its value.
 */
std::string ChestLootMap (const std::string& digestHex, int depth);

/**
 * A participant's chests on a map (spec section 3), in index order.
 * `entryDir` is the participant's entry gate direction ("" = the first
 * room's centre), exactly as passed to the engine.
 */
std::vector<Chest> ChestLayout (const Dungeon& dungeon,
                                const std::string& anchor,
                                const std::string& entryDir, int depth);

} // namespace rog

#endif // ROG_CHESTS_HPP
