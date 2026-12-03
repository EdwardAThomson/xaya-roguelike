#include "chests.hpp"

#include "dungeongame.hpp"
#include "hash.hpp"
#include "items.hpp"

namespace rog
{

std::string
ChestAnchor (const int64_t visitId, const std::string& name,
             const std::string& txid, const std::string& blockHash)
{
  return Sha256Hex ("rog-chest-anchor-v1\n" + std::to_string (visitId)
                    + "\n" + name + "\n" + txid + "\n" + blockHash);
}

uint32_t
HexU32 (const std::string& hex)
{
  uint32_t v = 0;
  for (size_t i = 0; i < 8 && i < hex.size (); i++)
    {
      const char c = hex[i];
      uint32_t d = 0;
      if (c >= '0' && c <= '9')
        d = c - '0';
      else if (c >= 'a' && c <= 'f')
        d = c - 'a' + 10;
      else if (c >= 'A' && c <= 'F')
        d = c - 'A' + 10;
      v = (v << 4) | d;
    }
  return v;
}

uint32_t
LemireReduce (const uint32_t x, const uint32_t n)
{
  return static_cast<uint32_t> (
      (static_cast<uint64_t> (x) * static_cast<uint64_t> (n)) >> 32);
}

std::string
ChestLootMap (const std::string& digestHex, const int depth)
{
  std::vector<const ItemDef*> pool;
  const int ceiling = 50 + 25 * depth;
  for (const auto& item : GetAllItems ())
    {
      const bool gear = item.type == "weapon" || item.type == "armor"
                          || item.type == "accessory";
      if ((gear && item.value <= ceiling)
            || item.id == "greater_health_potion")
        pool.push_back (&item);
    }

  uint32_t total = 0;
  for (const auto* def : pool)
    total += static_cast<uint32_t> (def->value);
  if (total == 0)
    return "";

  uint32_t r = LemireReduce (HexU32 (digestHex), total);
  for (const auto* def : pool)
    {
      const uint32_t w = static_cast<uint32_t> (def->value);
      if (r < w)
        return def->id;
      r -= w;
    }
  return pool.back ()->id;  /* Unreachable: r < total.  */
}

std::vector<Chest>
ChestLayout (const Dungeon& dungeon, const std::string& anchor,
             const std::string& entryDir, const int depth)
{
  constexpr int W = Dungeon::WIDTH;
  constexpr int H = Dungeon::HEIGHT;

  /* Walking distance from the entry point: breadth-first over Floor,
     8-connected, the same walk as the duel spacing (PlaceAlongWayIn).  The
     entry point is the start whatever its tile.  */
  const auto [ax, ay] = EntryPoint (dungeon, entryDir);
  std::vector<int> dist (W * H, -1);
  std::vector<std::pair<int, int>> queue;
  if (ax >= 0 && ax < W && ay >= 0 && ay < H)
    {
      queue.emplace_back (ax, ay);
      dist[ay * W + ax] = 0;
    }
  for (size_t head = 0; head < queue.size (); head++)
    {
      const auto [x, y] = queue[head];
      const int d = dist[y * W + x];
      for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++)
          {
            if (dx == 0 && dy == 0)
              continue;
            const int nx = x + dx;
            const int ny = y + dy;
            if (nx < 0 || nx >= W || ny < 0 || ny >= H)
              continue;
            if (dungeon.GetTile (nx, ny) != Tile::Floor)
              continue;
            if (dist[ny * W + nx] != -1)
              continue;
            dist[ny * W + nx] = d + 1;
            queue.emplace_back (nx, ny);
          }
    }

  /* Candidates in row-major order.  */
  std::vector<std::pair<int, int>> candidates;
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++)
      if (dungeon.GetTile (x, y) == Tile::Floor
            && dist[y * W + x] >= CHEST_MIN_DIST)
        candidates.emplace_back (x, y);

  const std::string countHex = Sha256Hex ("rog-chest-count-v1\n" + anchor);
  /* HexU32 of two hex digits is that one byte.  */
  const int byte31 = static_cast<int> (HexU32 (countHex.substr (62, 2)));
  int n = 1 + byte31 % CHEST_MAX;
  if (n > static_cast<int> (candidates.size ()))
    n = candidates.size ();

  std::vector<Chest> res;
  for (int k = 0; k < n; k++)
    {
      const std::string kStr = std::to_string (k);
      const std::string posHex
          = Sha256Hex ("rog-chest-pos-v1\n" + anchor + "\n" + kStr);
      const uint32_t r = LemireReduce (
          HexU32 (posHex), static_cast<uint32_t> (candidates.size ()));
      Chest c;
      c.index = k;
      c.x = candidates[r].first;
      c.y = candidates[r].second;
      c.itemId = ChestLootMap (
          Sha256Hex ("rog-chest-item-v1\n" + anchor + "\n" + kStr), depth);
      candidates.erase (candidates.begin () + r);
      res.push_back (c);
    }
  return res;
}

} // namespace rog
