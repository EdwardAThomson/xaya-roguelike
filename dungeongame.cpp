#include "dungeongame.hpp"
#include "hash.hpp"
#include "items.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>

namespace rog
{

namespace
{

/* Max-HP model shared with the on-chain player table (moveprocessor):
   maxHp = BASE_HP + effectiveConstitution * HP_PER_CON.  item.maxHealth
   is intentionally ignored (matches ComputePlayerStats).  */
constexpr int BASE_HP = 50;
constexpr int HP_PER_CON = 5;

int
RandRange (std::mt19937& rng, const int min, const int max)
{
  std::uniform_int_distribution<int> dist (min, max);
  return dist (rng);
}

/* Adds (sign=+1) or subtracts (sign=-1) an item's six effective-stat
   bonuses.  maxHealth is NOT applied here (see BASE_HP note above).  */
void
ApplyItemBonuses (PlayerStats& stats, const ItemDef& def, const int sign)
{
  stats.equipAttack += sign * def.attackPower;
  stats.equipDefense += sign * def.defense;
  stats.strength += sign * def.strength;
  stats.dexterity += sign * def.dexterity;
  stats.constitution += sign * def.constitution;
  stats.intelligence += sign * def.intelligence;
}

/** True iff `h` is exactly `len` lowercase hex digits.  */
bool
IsLowerHex (const std::string& h, const size_t len)
{
  if (h.size () != len)
    return false;
  for (const char c : h)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
      return false;
  return true;
}

} // anonymous namespace

std::string
CanonicalActionBody (const Action& a)
{
  switch (a.type)
    {
    case Action::Type::Move:
      return "move " + std::to_string (a.dx) + " " + std::to_string (a.dy);
    case Action::Type::Pickup:
      return "pickup";
    case Action::Type::UseItem:
      return "use " + a.itemId;
    case Action::Type::EnterGate:
      return "gate";
    case Action::Type::Wait:
      return "wait";
    case Action::Type::Equip:
      return "equip " + std::to_string (a.rowid) + " " + a.slot;
    case Action::Type::Unequip:
      return "unequip " + std::to_string (a.rowid);
    case Action::Type::Commit:
      return "commit " + a.hex;
    case Action::Type::Reveal:
      return "reveal " + a.hex;
    case Action::Type::Travel:
      return "travel " + std::to_string (a.dx) + " " + std::to_string (a.dy);
    }
  return "wait";  /* Unreachable; keeps every compiler quiet.  */
}

std::string
RunSalt (const int64_t visitId, const std::string& blockHash)
{
  return std::to_string (visitId) + ":" + blockHash;
}

std::string
DuelCommitPreimage (const int64_t visitId, const int round,
                     const int participant, const Action& action,
                     const std::string& saltHex)
{
  return "rog-duel-commit-v1\n"
       + std::to_string (visitId) + "\n"
       + std::to_string (round) + "\n"
       + std::to_string (participant) + "\n"
       + CanonicalActionBody (action) + "\n"
       + saltHex;
}

std::string
DuelCommitHash (const int64_t visitId, const int round,
                 const int participant, const Action& action,
                 const std::string& saltHex)
{
  return Sha256Hex (
      DuelCommitPreimage (visitId, round, participant, action, saltHex));
}

void
DungeonGame::RecomputeMaxHp (PlayerState& p)
{
  p.maxHp = BASE_HP + p.stats.constitution * HP_PER_CON;
  if (p.maxHp < p.hp)
    p.hp = p.maxHp;
}

/* ************************************************************************** */

int
DungeonGame::ManhattanDist (const int x1, const int y1,
                             const int x2, const int y2)
{
  return std::abs (x1 - x2) + std::abs (y1 - y2);
}

bool
DungeonGame::HasLineOfSight (const int x1, const int y1,
                              const int x2, const int y2) const
{
  /* Bresenham line - check all tiles along the line are non-wall.  */
  int dx = std::abs (x2 - x1);
  int dy = -std::abs (y2 - y1);
  int sx = x1 < x2 ? 1 : -1;
  int sy = y1 < y2 ? 1 : -1;
  int err = dx + dy;

  int cx = x1, cy = y1;
  while (cx != x2 || cy != y2)
    {
      if (dungeon.GetTile (cx, cy) == Tile::Wall
          && !(cx == x1 && cy == y1))
        return false;

      int e2 = 2 * err;
      if (e2 >= dy)
        {
          err += dy;
          cx += sx;
        }
      if (e2 <= dx)
        {
          err += dx;
          cy += sy;
        }
    }
  return true;
}

bool
DungeonGame::TravelInterrupted (const int actor) const
{
  const auto& p = players[actor];
  constexpr int r2 = TRAVEL_VIEW_RADIUS * TRAVEL_VIEW_RADIUS;
  auto inView = [&] (const int x, const int y)
    {
      const int dx = x - p.x;
      const int dy = y - p.y;
      return dx * dx + dy * dy <= r2 && HasLineOfSight (p.x, p.y, x, y);
    };

  for (const auto& m : monsters)
    if (m.alive && inView (m.x, m.y))
      return true;

  /* An ally in view is company, not an interruption.  In a fog duel "in
     view" is the symmetric Sees, so that it means the same thing here, to
     the round mode and to the clients' PSI query (fog spec section 11).  */
  if (mode == Mode::Duel)
    for (size_t i = 0; i < players.size (); i++)
      if (static_cast<int> (i) != actor && IsActive (i)
            && (fog ? Sees (p.x, p.y, players[i].x, players[i].y)
                    : inView (players[i].x, players[i].y)))
        return true;

  return false;
}

bool
DungeonGame::Sees (const int x1, const int y1,
                    const int x2, const int y2) const
{
  const int dx = x2 - x1;
  const int dy = y2 - y1;
  if (dx * dx + dy * dy > SIGHT_RADIUS * SIGHT_RADIUS)
    return false;
  /* One Bresenham direction can pass through different tiles from the
     other, so either counts: that is what makes this symmetric.  */
  return HasLineOfSight (x1, y1, x2, y2) || HasLineOfSight (x2, y2, x1, y1);
}

bool
DungeonGame::TerrainWalkable (const int x, const int y) const
{
  if (x < 0 || x >= Dungeon::WIDTH || y < 0 || y >= Dungeon::HEIGHT)
    return false;
  return dungeon.GetTile (x, y) != Tile::Wall;
}

std::vector<std::pair<int, int>>
DungeonGame::HiddenWalk (const int actor, const Action& action) const
{
  int x = players[actor].x;
  int y = players[actor].y;

  /* How many sub-steps the action still wants to take: a move takes one,
     a travel up to all of them, anything else none.  A blocked step ends
     the walk, and a blocked FIRST step means the action was never
     applicable, which a duel plays as a wait: both are "hold still".  */
  int steps = 0;
  const bool validDir = action.dx >= -1 && action.dx <= 1
                          && action.dy >= -1 && action.dy <= 1
                          && (action.dx != 0 || action.dy != 0);
  if (validDir && action.type == Action::Type::Move)
    steps = 1;
  else if (validDir && action.type == Action::Type::Travel)
    steps = TRAVEL_MAX_STEPS;

  std::vector<std::pair<int, int>> walk;
  walk.reserve (TRAVEL_MAX_STEPS);
  for (int k = 0; k < TRAVEL_MAX_STEPS; k++)
    {
      if (k < steps)
        {
          const int nx = x + action.dx;
          const int ny = y + action.dy;
          if (TerrainWalkable (nx, ny))
            {
              x = nx;
              y = ny;
            }
          else
            steps = 0;
        }
      walk.emplace_back (x, y);
    }
  return walk;
}

void
DungeonGame::BeginRound ()
{
  roundHidden = fog && players.size () == 2
                  && IsActive (0) && IsActive (1)
                  && !Sees (players[0].x, players[0].y,
                            players[1].x, players[1].y);
  std::fill (hiddenPending.begin (), hiddenPending.end (), 0);

  roundOpenX.assign (players.size (), 0);
  roundOpenY.assign (players.size (), 0);
  for (size_t i = 0; i < players.size (); i++)
    {
      roundOpenX[i] = players[i].x;
      roundOpenY[i] = players[i].y;
    }
}

int
DungeonGame::OpponentAtRoundOpen (const int x, const int y,
                                  const int self) const
{
  for (size_t j = 0; j < players.size (); j++)
    if (static_cast<int> (j) != self && IsActive (j)
          && j < roundOpenX.size ()
          && roundOpenX[j] == x && roundOpenY[j] == y)
      return j;
  return -1;
}

void
DungeonGame::ResolveHiddenRound ()
{
  /* Both duellists walk in lockstep, not in canonical order (fog spec
     section 3b): what matters is whether they came into sight during the
     round, and that must not depend on who is listed first.  */
  std::vector<std::pair<int, int>> walk[2];
  for (int i = 0; i < 2; i++)
    {
      if (hiddenPending[i])
        walk[i] = HiddenWalk (i, hiddenMoves[i]);
      else
        walk[i].assign (TRAVEL_MAX_STEPS,
                        std::make_pair (players[i].x, players[i].y));
    }

  const std::pair<int, int> start[2] = {
    {players[0].x, players[0].y},
    {players[1].x, players[1].y},
  };
  auto at = [&] (const int i, const int k)
    {
      return k == 0 ? start[i] : walk[i][k - 1];
    };

  /* k* is the first sub-step after which they are in contact.  Both stop
     there, whatever their actions had left.  */
  int last = TRAVEL_MAX_STEPS;
  bool contact = false;
  for (int k = 1; k <= TRAVEL_MAX_STEPS; k++)
    {
      const auto a = at (0, k);
      const auto b = at (1, k);
      if (Sees (a.first, a.second, b.first, b.second))
        {
          last = k;
          contact = true;
          break;
        }
    }

  auto pos0 = at (0, last);
  auto pos1 = at (1, last);

  /* Two duellists who were not in contact a sub-step ago are at least two
     tiles apart, so they can only meet on one tile by both stepping onto
     it.  Whoever stepped onto it stays where it was instead, participant
     1 if both did; that tile is free for the same reason.  */
  if (contact && pos0 == pos1)
    {
      if (at (1, last) != at (1, last - 1))
        pos1 = at (1, last - 1);
      else
        pos0 = at (0, last - 1);
    }

  players[0].x = pos0.first;
  players[0].y = pos0.second;
  players[1].x = pos1.first;
  players[1].y = pos1.second;
  std::fill (hiddenPending.begin (), hiddenPending.end (), 0);
}

int
DungeonGame::FirstActive () const
{
  for (size_t i = 0; i < players.size (); i++)
    if (IsActive (i))
      return i;
  return -1;
}

int
DungeonGame::ActiveCount () const
{
  int n = 0;
  for (size_t i = 0; i < players.size (); i++)
    if (IsActive (i))
      n++;
  return n;
}

int
DungeonGame::NextActiveAfter (const int i) const
{
  for (size_t j = i + 1; j < players.size (); j++)
    if (IsActive (j))
      return j;
  return -1;
}

int
DungeonGame::PlayerAt (const int x, const int y) const
{
  for (size_t i = 0; i < players.size (); i++)
    if (IsActive (i) && players[i].x == x && players[i].y == y)
      return i;
  return -1;
}

bool
DungeonGame::IsWalkable (const int x, const int y, const int self) const
{
  if (x < 0 || x >= Dungeon::WIDTH || y < 0 || y >= Dungeon::HEIGHT)
    return false;

  const Tile t = dungeon.GetTile (x, y);
  if (t == Tile::Wall)
    return false;

  /* Check no living monster at this position.  */
  for (const auto& m : monsters)
    if (m.alive && m.x == x && m.y == y)
      return false;

  /* Check no other active participant at this position (spec §5; with one
     participant this never triggers, preserving solo behaviour).  */
  const int occ = PlayerAt (x, y);
  if (occ != -1 && occ != self)
    return false;

  return true;
}

Monster*
DungeonGame::MonsterAt (const int x, const int y)
{
  for (auto& m : monsters)
    if (m.alive && m.x == x && m.y == y)
      return &m;
  return nullptr;
}

GroundItem*
DungeonGame::ItemAt (const int x, const int y)
{
  for (auto& item : groundItems)
    if (item.x == x && item.y == y)
      return &item;
  return nullptr;
}

void
DungeonGame::SpawnGroundItems ()
{
  const int count = RandRange (rng, 6, 12);

  /* Get items appropriate for this depth.  */
  auto spawnable = GetSpawnableItems (depth);

  /* Always include gold and health potions.  */
  const auto* goldDef = LookupItem ("gold_coins");
  const auto* potionDef = LookupItem ("health_potion");

  for (int i = 0; i < count; i++)
    {
      auto [x, y] = dungeon.GetRandomFloorPosition (rng);
      if (x < 0)
        continue;

      /* Never on a participant's spawn tile.  */
      bool onPlayer = false;
      for (const auto& p : players)
        if (x == p.x && y == p.y)
          {
            onPlayer = true;
            break;
          }
      if (onPlayer)
        continue;

      GroundItem gi;
      gi.x = x;
      gi.y = y;

      /* 30% gold, 25% health potion, 45% random equipment/item.  */
      const int roll = RandRange (rng, 1, 100);
      if (roll <= 30 && goldDef != nullptr)
        {
          gi.itemId = "gold_coins";
          gi.quantity = RandRange (rng, 1 + depth, 5 + depth * 3);
        }
      else if (roll <= 55 && potionDef != nullptr)
        {
          gi.itemId = "health_potion";
          gi.quantity = 1;
        }
      else if (!spawnable.empty ())
        {
          std::uniform_int_distribution<size_t> dist (0, spawnable.size () - 1);
          gi.itemId = spawnable[dist (rng)]->id;
          gi.quantity = 1;
        }
      else
        continue;

      groundItems.push_back (gi);
    }
}

void
DungeonGame::PlayerDied (const int i)
{
  players[i].hp = 0;
  players[i].dead = true;
  players[i].deathSeq = ++deathCounter;
  if (FirstActive () == -1)
    gameOver = true;
}

void
DungeonGame::CheckDuelEnd ()
{
  if (mode != Mode::Duel || duelWinner != -1)
    return;
  if (ActiveCount () > 1)
    return;

  /* Exactly one left: they win where they stand -- the arena is the
     fight, not the exit (spec section 5).  */
  const int survivor = FirstActive ();
  if (survivor != -1)
    duelWinner = survivor;
  else
    {
      /* Nobody active.  A monster pass that killed both duellists is
         resolved in favour of whoever died LATER; a participant who
         conceded or went absent rather than dying never wins here,
         because the other side was still active at that moment and the
         duel was already latched above.  */
      int best = -1;
      for (size_t i = 0; i < players.size (); i++)
        if (players[i].deathSeq > 0
            && (best == -1 || players[i].deathSeq > players[best].deathSeq))
          best = static_cast<int> (i);
      duelWinner = best;
    }

  gameOver = true;
}

void
DungeonGame::ReseedForRound ()
{
  /* HashSeed(s_0 + ":" + s_1 + ... + ":" + t) over the salts revealed
     this round, in canonical order (spec section 3).  Neither player can
     predict the round's rolls when choosing an action -- each knows only
     its own salt -- and neither can bias the seed, because the
     commitment bound the salt before the other was known.  A duel always
     has two active participants (it ends the moment one is left), so in
     practice this is exactly the spec's two-salt formula.  */
  std::string material;
  for (size_t i = 0; i < players.size (); i++)
    {
      if (roundSalts[i].empty ())
        continue;
      material += roundSalts[i] + ":";
    }
  material += std::to_string (roundIndex);
  rng.seed (HashSeed (material));
}

void
DungeonGame::MarkVisited (const int i)
{
  if (mode != Mode::Coop)
    return;
  auto& p = players[i];
  if (p.x < 0 || p.x >= Dungeon::WIDTH || p.y < 0 || p.y >= Dungeon::HEIGHT)
    return;
  if (p.visited.empty ())
    p.visited.assign (Dungeon::WIDTH * Dungeon::HEIGHT, 0);
  p.visited[p.y * Dungeon::WIDTH + p.x] = 1;
}

void
DungeonGame::MarkAllVisited ()
{
  for (size_t i = 0; i < players.size (); i++)
    if (IsActive (i))
      MarkVisited (i);
}

bool
DungeonGame::HasVisited (const int i, const int x, const int y) const
{
  if (i < 0 || i >= static_cast<int> (players.size ()))
    return false;
  const auto& v = players[i].visited;
  if (v.empty () || x < 0 || x >= Dungeon::WIDTH
        || y < 0 || y >= Dungeon::HEIGHT)
    return false;
  return v[y * Dungeon::WIDTH + x] != 0;
}

std::pair<int, int>
EntryPoint (const Dungeon& dungeon, const std::string& entryDir)
{
  /* Gate entry: the tile one step inward from that gate.  */
  if (!entryDir.empty ())
    for (const auto& gate : dungeon.GetGates ())
      if (gate.direction == entryDir)
        {
          int cx = gate.x;
          int cy = gate.y;
          if (entryDir == "north") cy += 1;
          else if (entryDir == "south") cy -= 1;
          else if (entryDir == "east") cx -= 1;
          else if (entryDir == "west") cx += 1;
          return {cx, cy};
        }

  /* Room-centre spawn.  */
  const auto& rooms = dungeon.GetRooms ();
  if (!rooms.empty ())
    return {rooms[0].centerX (), rooms[0].centerY ()};
  return {Dungeon::WIDTH / 2, Dungeon::HEIGHT / 2};
}

void
DungeonGame::PlacePlayer (const int i, const std::string& entryDir,
                          const bool late)
{
  auto& p = players[i];

  /* At the start of a run the participants are placed in canonical order
     before any monster exists, so only those placed earlier are in the
     way.  A join in progress (spec section 12) walks into a live board:
     anyone active and any living monster occupies their tile, and the
     ring scan below separates the joiner from them the same way.  */
  auto taken = [&] (const int x, const int y)
    {
      if (late)
        {
          for (size_t j = 0; j < players.size (); j++)
            if (static_cast<int> (j) != i && IsActive (j)
                  && players[j].x == x && players[j].y == y)
              return true;
          for (const auto& m : monsters)
            if (m.alive && m.x == x && m.y == y)
              return true;
          return false;
        }
      for (int j = 0; j < i; j++)
        if (players[j].x == x && players[j].y == y)
          return true;
      return false;
    };

  /* Gate entry: the tile one step inward from that gate; otherwise the
     first room's centre (EntryPoint).  */
  const auto [cx, cy] = EntryPoint (dungeon, entryDir);

  p.anchorX = cx;
  p.anchorY = cy;

  /* A duel spaces its participants out along the way in (pvp spec
     section 2d): participant i stands DUEL_SPAWN_SPACING * i walking steps
     from its anchor, so the duellists still arrive where they walked in but
     do not start in contact.  Co-op never takes this path, and neither does
     participant 0, whose spot is exactly the co-op one.  */
  if (mode == Mode::Duel && i > 0
        && PlaceAlongWayIn (i, cx, cy, DUEL_SPAWN_SPACING * i))
    return;

  /* The first participant to claim this spot takes it: for a gate entry
     that is the gate mouth (solo behaviour, byte-identical, deliberately
     without a wall check so an existing settled run cannot change its
     spawn), for a centre entry the room centre.  */
  if (!taken (cx, cy))
    {
      p.x = cx;
      p.y = cy;
      return;
    }

  /* Contested: a later participant scans outward in a deterministic ring
     order (spec section 2a): radius 1, 2, ... with dy-major, dx-minor
     iteration, first in-bounds non-wall tile not already occupied.  Draws
     no RNG.  Two participants who entered through the SAME gate land here,
     as do later participants sharing the room centre.  */
  for (int r = 1; r < std::max (Dungeon::WIDTH, Dungeon::HEIGHT); r++)
    for (int dy = -r; dy <= r; dy++)
      for (int dx = -r; dx <= r; dx++)
        {
          if (std::max (std::abs (dx), std::abs (dy)) != r)
            continue;
          const int nx = cx + dx;
          const int ny = cy + dy;
          if (nx < 0 || nx >= Dungeon::WIDTH
              || ny < 0 || ny >= Dungeon::HEIGHT)
            continue;
          if (dungeon.GetTile (nx, ny) == Tile::Wall)
            continue;
          if (taken (nx, ny))
            continue;
          p.x = nx;
          p.y = ny;
          return;
        }

  /* Unreachable in practice; keep the anchor as a last resort.  */
  p.x = cx;
  p.y = cy;
}

bool
DungeonGame::PlaceAlongWayIn (const int i, const int ax, const int ay,
                               const int target)
{
  /* A fog duel wants its duellists out of sight of each other from the
     first round (fog spec section 2, "Fog spawn").  Only when the anchor's area has
     no such tile does it fall back to the plain spacing below.  */
  if (fog && PlaceOutOfSight (i, ax, ay, target))
    return true;

  /* Breadth-first over walkable floor from the anchor, 8-connected because
     moves are, with neighbours visited dy-major then dx-minor so the order
     is fixed.  Gate tiles neither pass nor qualify: standing on one is a
     keystroke away from conceding.  The anchor itself is always the start,
     wall or not, like the anchor rule it extends.  */
  std::vector<int> dist (Dungeon::WIDTH * Dungeon::HEIGHT, -1);
  std::vector<std::pair<int, int>> queue;
  queue.emplace_back (ax, ay);
  dist[ay * Dungeon::WIDTH + ax] = 0;

  int bestX = -1, bestY = -1, bestDist = -1;
  for (size_t head = 0; head < queue.size (); head++)
    {
      const auto [x, y] = queue[head];
      const int d = dist[y * Dungeon::WIDTH + x];

      /* The first free floor tile at the greatest distance reached so far;
         popping in BFS order makes it the first one at exactly `target`
         whenever the anchor's area extends that far.  */
      bool free = dungeon.GetTile (x, y) == Tile::Floor;
      for (int j = 0; j < i && free; j++)
        if (players[j].x == x && players[j].y == y)
          free = false;
      if (free && d > bestDist)
        {
          bestX = x;
          bestY = y;
          bestDist = d;
          if (d == target)
            break;
        }
      if (d == target)
        continue;

      for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++)
          {
            if (dx == 0 && dy == 0)
              continue;
            const int nx = x + dx;
            const int ny = y + dy;
            if (nx < 0 || nx >= Dungeon::WIDTH
                || ny < 0 || ny >= Dungeon::HEIGHT)
              continue;
            if (dungeon.GetTile (nx, ny) != Tile::Floor)
              continue;
            if (dist[ny * Dungeon::WIDTH + nx] != -1)
              continue;
            dist[ny * Dungeon::WIDTH + nx] = d + 1;
            queue.emplace_back (nx, ny);
          }
    }

  if (bestDist < 0)
    return false;
  players[i].x = bestX;
  players[i].y = bestY;
  return true;
}

bool
DungeonGame::PlaceOutOfSight (const int i, const int ax, const int ay,
                               const int target)
{
  /* The same breadth-first walk as PlaceAlongWayIn, in the same order,
     but carried on past `target` until it dequeues a tile that qualifies:
     floor, free, at least `target` steps in, and seen by no participant
     placed before this one.  */
  std::vector<int> dist (Dungeon::WIDTH * Dungeon::HEIGHT, -1);
  std::vector<std::pair<int, int>> queue;
  queue.emplace_back (ax, ay);
  dist[ay * Dungeon::WIDTH + ax] = 0;

  for (size_t head = 0; head < queue.size (); head++)
    {
      const auto [x, y] = queue[head];
      const int d = dist[y * Dungeon::WIDTH + x];

      if (d >= target && dungeon.GetTile (x, y) == Tile::Floor)
        {
          bool ok = true;
          for (int j = 0; j < i && ok; j++)
            if ((players[j].x == x && players[j].y == y)
                  || Sees (players[j].x, players[j].y, x, y))
              ok = false;
          if (ok)
            {
              players[i].x = x;
              players[i].y = y;
              return true;
            }
        }

      for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++)
          {
            if (dx == 0 && dy == 0)
              continue;
            const int nx = x + dx;
            const int ny = y + dy;
            if (nx < 0 || nx >= Dungeon::WIDTH
                || ny < 0 || ny >= Dungeon::HEIGHT)
              continue;
            if (dungeon.GetTile (nx, ny) != Tile::Floor)
              continue;
            if (dist[ny * Dungeon::WIDTH + nx] != -1)
              continue;
            dist[ny * Dungeon::WIDTH + nx] = d + 1;
            queue.emplace_back (nx, ny);
          }
    }

  return false;
}

/* ************************************************************************** */

DungeonGame
DungeonGame::Create (const std::string& seed, const int depth,
                      const PlayerStats& stats, const int hp, const int maxHp,
                      const PotionList& startingPotions,
                      const std::vector<Gate>& constraints,
                      const std::string& entryDir,
                      const EntryInventory& entryInventory,
                      const std::string& runSalt)
{
  PlayerSetup setup;
  setup.stats = stats;
  setup.hp = hp;
  setup.maxHp = maxHp;
  setup.potions = startingPotions;
  setup.inventory = entryInventory;
  setup.entryDir = entryDir;
  return CreateMulti (seed, depth, {setup}, constraints, runSalt);
}

DungeonGame
DungeonGame::CreateMulti (const std::string& seed, const int depth,
                           const std::vector<PlayerSetup>& setups,
                           const std::vector<Gate>& constraints,
                           const std::string& runSalt)
{
  return Build (seed, depth, setups, constraints, Mode::Coop, false,
                runSalt);
}

DungeonGame
DungeonGame::Build (const std::string& seed, const int depth,
                     const std::vector<PlayerSetup>& setups,
                     const std::vector<Gate>& constraints, const Mode mode,
                     const bool fog, const std::string& runSalt)
{
  DungeonGame game;
  game.depth = depth;
  /* Set before placement: a duel places its participants differently,
     and a fog duel differently again.  */
  game.mode = mode;
  game.fog = fog;
  game.players.assign (setups.size (), PlayerState ());

  for (size_t i = 0; i < setups.size (); i++)
    {
      auto& p = game.players[i];
      const auto& s = setups[i];
      p.stats = s.stats;
      p.hp = s.hp;
      p.maxHp = s.maxHp;

      /* Split the entry inventory into equipped (by slot) and bag.  The
         stats passed in are ALREADY effective (base + entry-equipped), so
         we do NOT re-apply equipped bonuses here; equip/unequip actions
         mutate by delta.  */
      for (const auto& item : s.inventory)
        {
          if (item.slot == "bag")
            p.bag.push_back ({item.rowid, item.itemId});
          else
            p.equipped[item.slot] = {item.rowid, item.itemId};
        }
    }

  game.turnCount = 0;
  game.gameOver = false;
  game.curTurn = 0;
  game.roundCommits.assign (setups.size (), std::string ());
  game.roundSalts.assign (setups.size (), std::string ());
  game.hiddenMoves.assign (setups.size (), Action ());
  game.hiddenPending.assign (setups.size (), 0);

  /* Seed the RNG from the dungeon seed (FNV-1a - cross-language).  A
     visit's run salt (ENGINE_BATCH item 19, see RunSalt) makes the
     monsters and floor loot fresh on every visit; the map is generated
     from its own stream below and stays the segment's.  */
  std::string gameSeed = seed + ":game:" + std::to_string (depth);
  if (!runSalt.empty ())
    gameSeed += ":" + runSalt;
  game.rng = std::mt19937 (HashSeed (gameSeed));

  /* Generate the dungeon.  When the segment was discovered with a gate
     aligned to its neighbour, regenerate with that same constraint so the
     layout is byte-identical to discovery (and to the frontend).  */
  game.dungeon = constraints.empty ()
      ? Dungeon::Generate (seed, depth)
      : Dungeon::Generate (seed, depth, constraints);

  /* Place the participants in canonical order (draws no RNG).  One who
     joins the run in progress (co-op only, spec section 12) is pending:
     off the board, and placed only when the log reaches their join
     index.  Their coordinates are parked off the map so no placement or
     clearance below can see them.  */
  for (size_t i = 0; i < setups.size (); i++)
    {
      auto& p = game.players[i];
      p.entryDir = setups[i].entryDir;
      if (mode == Mode::Coop && setups[i].joinAt > 0)
        {
          p.pending = true;
          p.joinAt = setups[i].joinAt;
          p.x = -1;
          p.y = -1;
          continue;
        }
      game.PlacePlayer (i, setups[i].entryDir);
    }

  /* A fog duel is fought in a clean arena: no monsters and no ground
     items (fog spec section 2).  Either would make one client's world
     depend on where the hidden opponent is.  Skipping the spawns moves
     the RNG stream, which is harmless because a duel reseeds before every
     round's actions.  */
  if (!fog)
    {
      /* Spawn monsters (away from players).  A co-op run spawns for the
         participants who walk in at the start, +50% per extra one
         (ENGINE_BATCH item 18); each later arrival brings their own share
         (ActivateDue).  A duel's arena is the segment's solo population,
         as it always was.  */
      int present = 0;
      for (const auto& p : game.players)
        if (!p.pending)
          ++present;
      const int count = mode == Mode::Coop
          ? ScaledMonsterCount (depth, present)
          : BaseMonsterCount (depth);
      game.monsters = SpawnMonsters (game.dungeon, depth, game.rng, count,
                                     {}, nullptr);

      /* Remove any monster that spawned on or near where a participant
         walked in.  In co-op that is the entry spot, not each
         participant's own tile: a party coming through one gate clears
         one patch, so the clear no longer eats more of a bigger party's
         population (item 18).  For a solo run the two are the same tile.
         A duellist is spaced away from their entry spot on purpose, and
         keeps the clear around where they actually stand.  */
      const bool byAnchor = mode == Mode::Coop;
      game.monsters.erase (
        std::remove_if (game.monsters.begin (), game.monsters.end (),
          [&game, byAnchor] (const Monster& m)
            {
              for (const auto& p : game.players)
                {
                  if (p.pending)
                    continue;
                  const int px = byAnchor ? p.anchorX : p.x;
                  const int py = byAnchor ? p.anchorY : p.y;
                  if (ManhattanDist (m.x, m.y, px, py) < 5)
                    return true;
                }
              return false;
            }),
        game.monsters.end ());

      /* Spawn ground items.  */
      game.SpawnGroundItems ();
    }

  /* Add each participant's starting potions to their session loot.  */
  for (size_t i = 0; i < setups.size (); i++)
    for (const auto& [potionId, qty] : setups[i].potions)
      if (qty > 0)
        game.players[i].loot.push_back ({potionId, qty});

  /* Where everyone walked in counts as stood on (chests; solo and co-op
     only, MarkVisited ignores a duel).  */
  game.MarkAllVisited ();

  return game;
}

DungeonGame
DungeonGame::Replay (const std::string& seed, const int depth,
                      const PlayerStats& stats, const int hp, const int maxHp,
                      const PotionList& startingPotions,
                      const std::vector<Action>& actions,
                      const std::vector<Gate>& constraints,
                      const std::string& entryDir,
                      const EntryInventory& entryInventory,
                      const std::string& runSalt)
{
  auto game = Create (seed, depth, stats, hp, maxHp, startingPotions,
                      constraints, entryDir, entryInventory, runSalt);

  for (const auto& action : actions)
    {
      if (!game.ProcessAction (action))
        break;  /* Invalid action - stop replay here.  */
    }

  return game;
}

DungeonGame
DungeonGame::ReplayMulti (const std::string& seed, const int depth,
                           const std::vector<PlayerSetup>& setups,
                           const std::vector<LoggedAction>& actions,
                           const std::vector<Gate>& constraints,
                           const std::string& runSalt)
{
  auto game = CreateMulti (seed, depth, setups, constraints, runSalt);

  for (const auto& la : actions)
    {
      if (!game.ProcessAction (la.actor, la.action))
        break;  /* Invalid action or wrong turn - stop replay here.  */
    }

  return game;
}

DungeonGame
DungeonGame::CreateDuel (const std::string& seed, const int depth,
                          const std::vector<PlayerSetup>& setups,
                          const int64_t visitId,
                          const std::vector<Gate>& constraints,
                          const bool fog, const std::string& runSalt)
{
  /* The arena is an ordinary segment: same dungeon, same monsters, same
     ground items (spec section 8).  Only the spawn spacing (section 2d)
     and the round protocol differ, and round 0 opens on its commit step.
     A fog duel clears the arena and spawns out of sight (Build).  */
  auto game = Build (seed, depth, setups, constraints, Mode::Duel, fog,
                     runSalt);
  game.duelVisitId = visitId;
  game.phase = Phase::Commit;
  game.roundIndex = 0;
  game.BeginRound ();
  return game;
}

DungeonGame
DungeonGame::ReplayDuel (const std::string& seed, const int depth,
                          const std::vector<PlayerSetup>& setups,
                          const int64_t visitId,
                          const std::vector<LoggedAction>& actions,
                          const std::vector<Gate>& constraints,
                          const bool fog, const std::string& runSalt)
{
  auto game = CreateDuel (seed, depth, setups, visitId, constraints, fog,
                          runSalt);

  for (const auto& la : actions)
    {
      if (!game.ProcessAction (la.actor, la.action))
        break;  /* Broken round protocol, bad commitment, or wrong turn.  */
    }

  return game;
}

/* ************************************************************************** */

bool
DungeonGame::ProcessAction (const int actor, const Action& action)
{
  if (gameOver)
    return false;

  /* Round structure (spec §2): only the expected participant may act.
     With one participant this is always index 0.  */
  if (actor < 0 || actor >= static_cast<int> (players.size ()))
    return false;
  if (actor != curTurn || !IsActive (actor))
    return false;

  const bool isCommit = action.type == Action::Type::Commit;
  const bool isReveal = action.type == Action::Type::Reveal;

  if (mode != Mode::Duel)
    {
      /* Co-op and solo: the commit/reveal entries do not exist here, and
         an inapplicable action fails the replay exactly as before.  */
      if (isCommit || isReveal)
        return false;
      if (!ApplyActionEffects (actor, action))
        return false;
      /* The mover's new tile, and an ally's after a swap.  */
      MarkAllVisited ();

      actionLog.push_back (action);
      mergedLog.push_back ({actor, action});
      turnCount++;
      AdvanceTurn (actor);
      ActivateDue ();
      return true;
    }

  /* ---- Duel: commit, then reveal, then apply (pvp spec section 2) ---- */

  switch (phase)
    {
    case Phase::Commit:
      {
        if (!isCommit || !IsLowerHex (action.hex, 64))
          return false;
        roundCommits[actor] = action.hex;
        break;
      }

    case Phase::Reveal:
      {
        /* A reveal is only ever sent once BOTH commits are in, which the
           phase itself enforces: the log simply cannot hold a reveal
           before the round's commits.  */
        if (!isReveal || !IsLowerHex (action.hex, 32))
          return false;
        roundSalts[actor] = action.hex;
        break;
      }

    case Phase::Act:
      {
        if (isCommit || isReveal)
          return false;

        /* The commitment must open to exactly the action that follows
           it (spec section 6).  Because the opponent consented to this
           log, neither side can later claim a different choice.  */
        if (DuelCommitHash (duelVisitId, roundIndex, actor, action,
                            roundSalts[actor])
              != roundCommits[actor])
          return false;

        /* An action that the round has overtaken -- the opponent took
           the tile first, the monster is already dead, the potion is
           gone -- is applied as a wait (spec section 2).  Both clients
           reach that conclusion from public data, and the log still
           records what was committed to, so the commitment above keeps
           verifying.  */
        /* A hidden round's movement is held back and walked in lockstep
           once both actions are in (fog spec section 3b).  Everything
           else touches only its own player and takes effect now, before
           sub-step 1; that includes a gate exit, which concedes on the
           spot exactly as in an open round.  */
        if (roundHidden && (action.type == Action::Type::Move
                              || action.type == Action::Type::Travel))
          {
            hiddenMoves[actor] = action;
            hiddenPending[actor] = 1;
            break;
          }

        if (!ApplyActionEffects (actor, action))
          {
            Action wait;
            wait.type = Action::Type::Wait;
            ApplyActionEffects (actor, wait);
          }
        break;
      }
    }

  actionLog.push_back (action);
  mergedLog.push_back ({actor, action});
  turnCount++;

  if (phase != Phase::Act)
    {
      /* Still collecting this round's commits or reveals: pass along,
         and move to the next step once every active participant has
         supplied one.  */
      const int next = NextActiveAfter (actor);
      if (next != -1)
        {
          curTurn = next;
          return true;
        }

      if (phase == Phase::Commit)
        phase = Phase::Reveal;
      else
        {
          ReseedForRound ();
          phase = Phase::Act;
        }

      const int first = FirstActive ();
      curTurn = first == -1 ? 0 : first;
      return true;
    }

  /* An applied action can end the duel on the spot (a kill, or a
     concession through a gate).  */
  CheckDuelEnd ();
  if (gameOver)
    return true;

  const int next = NextActiveAfter (actor);
  if (next != -1)
    {
      curTurn = next;
      return true;
    }

  /* Round over.  A hidden round's movement happens now, both walks at
     once.  */
  if (roundHidden)
    ResolveHiddenRound ();

  /* The monsters take their pass -- they treat both
     duellists as targets (spec section 8) -- and only then is the duel
     re-examined, so a pass that kills both plays out in full and is
     resolved by death order.  */
  ProcessMonsterTurns ();
  CheckDuelEnd ();
  if (gameOver)
    return true;

  roundIndex++;
  phase = Phase::Commit;
  std::fill (roundCommits.begin (), roundCommits.end (), std::string ());
  std::fill (roundSalts.begin (), roundSalts.end (), std::string ());
  BeginRound ();
  const int first = FirstActive ();
  curTurn = first == -1 ? 0 : first;
  return true;
}

bool
DungeonGame::ApplyActionEffects (const int actor, const Action& action)
{
  auto& p = players[actor];
  bool validAction = false;

  switch (action.type)
    {
    case Action::Type::Move:
      {
        if (action.dx < -1 || action.dx > 1
            || action.dy < -1 || action.dy > 1
            || (action.dx == 0 && action.dy == 0))
          return false;

        const int nx = p.x + action.dx;
        const int ny = p.y + action.dy;

        /* Moving into a monster = attack.  */
        Monster* target = MonsterAt (nx, ny);
        if (target != nullptr)
          {
            auto result = PlayerAttackMonster (p.stats, target->defense, rng);
            if (result.hit)
              {
                /* Contribution is capped at the target's remaining HP so
                   overkill does not inflate the pro-rata split (spec §5).  */
                p.damageDealt += std::min (result.damage, target->hp);
                target->hp -= result.damage;
                if (target->hp <= 0)
                  {
                    target->alive = false;
                    /* XP per kill scales with depth so pushing deeper levels
                       faster: floor(xpValue * (1 + (depth-1) * 0.15)).  The
                       award goes to the killer's own counter (what solo
                       claims verify against) AND the run pool (what the
                       multiplayer pro-rata split draws from).  */
                    const int xpAward = static_cast<int> (std::floor (
                        target->xpValue * (1.0 + (depth - 1) * 0.15)));
                    p.totalXp += xpAward;
                    xpPool += xpAward;
                    p.totalKills++;

                    /* Monster drops (35% chance). */
                    if (RandRange (rng, 1, 100) <= 35)
                      {
                        const int dropRoll = RandRange (rng, 1, 100);
                        if (dropRoll <= 50)
                          {
                            /* Gold.  Multiplayer: to the kill-gold pool for
                               the pro-rata split.  Solo: to the floor,
                               byte-identical to the original behaviour.  */
                            const int amt = RandRange (rng, 1, 5 + depth * 3);
                            if (players.size () > 1)
                              killGoldPool += amt;
                            else
                              groundItems.push_back (
                                  {target->x, target->y, "gold_coins", amt});
                          }
                        else if (dropRoll <= 75)
                          {
                            groundItems.push_back (
                                {target->x, target->y, "health_potion", 1});
                          }
                        else
                          {
                            /* Random equipment. */
                            auto spawnable = GetSpawnableItems (depth);
                            if (!spawnable.empty ())
                              {
                                std::uniform_int_distribution<size_t> dist (
                                    0, spawnable.size () - 1);
                                groundItems.push_back (
                                    {target->x, target->y,
                                     spawnable[dist (rng)]->id, 1});
                              }
                          }
                      }
                  }
              }
            validAction = true;
          }
        else if (mode == Mode::Duel
                 && OpponentAtRoundOpen (nx, ny, actor) != -1)
          {
            /* Moving into a hostile participant is an attack (pvp spec
               section 4), judged against where they stood when the round
               opened (ENGINE_BATCH item 17).  Both duellists chose
               against that board, so a bump at a tile the opponent is
               stepping off this same round still lands: otherwise whether
               it hit or walked in would turn on whose name sorts first.  */
            const int victim = OpponentAtRoundOpen (nx, ny, actor);
            auto& d = players[victim];
            const auto result
                = PlayerAttackPlayer (p.stats, d.stats, rng);
            if (result.hit)
              {
                /* Tracked apart from `damageDealt`: the co-op pools are
                   split by damage dealt to MONSTERS (spec section 8).  */
                p.pvpDamage += std::min (result.damage, d.hp);
                d.hp -= result.damage;
                if (d.hp <= 0)
                  PlayerDied (victim);
              }
            validAction = true;
          }
        else if (mode == Mode::Coop && PlayerAt (nx, ny) != -1
                 && PlayerAt (nx, ny) != actor)
          {
            /* Bumping an ally swaps places (ENGINE_BATCH item 16), so a
               one-wide corridor no longer stops a party.  No tile ever
               holds two players.  PlayerAt sees only the active, so the
               dead, the absent, the exited and anyone still waiting to
               walk in can never be swapped with.  The ally's new tile is
               the one the mover is leaving, which is floor by
               construction.  */
            auto& ally = players[PlayerAt (nx, ny)];
            ally.x = p.x;
            ally.y = p.y;
            p.x = nx;
            p.y = ny;
            validAction = true;
          }
        else if (IsWalkable (nx, ny, actor))
          {
            /* In a duel a tile the opponent only stepped onto during this
               round is not a bump (it was empty when both chose): it is
               simply occupied, IsWalkable refuses it, and the move is
               played as a wait.  */
            p.x = nx;
            p.y = ny;
            validAction = true;
          }
        else
          return false;  /* Can't move there.  */
      }
      break;

    case Action::Type::Pickup:
      {
        GroundItem* item = ItemAt (p.x, p.y);
        if (item == nullptr)
          return false;

        /* Gold goes directly to total.  */
        if (item->itemId == "gold_coins")
          {
            p.totalGold += item->quantity;
          }
        else
          {
            /* Add to loot.  */
            bool found = false;
            for (auto& l : p.loot)
              if (l.itemId == item->itemId)
                {
                  l.quantity += item->quantity;
                  found = true;
                  break;
                }
            if (!found)
              p.loot.push_back ({item->itemId, item->quantity});
          }

        /* Remove from ground.  */
        groundItems.erase (
          std::remove_if (groundItems.begin (), groundItems.end (),
            [&] (const GroundItem& gi)
              { return gi.x == p.x && gi.y == p.y
                       && gi.itemId == item->itemId; }),
          groundItems.end ());

        validAction = true;
      }
      break;

    case Action::Type::UseItem:
      {
        const ItemDef* def = LookupItem (action.itemId);
        if (def == nullptr || !def->consumable || def->healAmount <= 0)
          return false;

        /* Check if the participant has this item in session loot.  */
        bool used = false;
        for (auto& l : p.loot)
          if (l.itemId == action.itemId && l.quantity > 0)
            {
              l.quantity--;
              p.hp = std::min (p.hp + def->healAmount, p.maxHp);
              used = true;
              break;
            }
        if (!used)
          return false;

        validAction = true;
      }
      break;

    case Action::Type::EnterGate:
      {
        /* Check the participant is on a gate tile.  */
        if (dungeon.GetTile (p.x, p.y) != Tile::Gate)
          return false;

        /* Find which gate this is.  */
        for (const auto& gate : dungeon.GetGates ())
          if (gate.x == p.x && gate.y == p.y)
            {
              p.exitGate = gate.direction;
              break;
            }

        p.exited = true;
        if (FirstActive () == -1)
          gameOver = true;
        validAction = true;
      }
      break;

    case Action::Type::Equip:
      {
        /* Must be a banked bag item (this-run pickups live in `loot`).  */
        auto it = std::find_if (p.bag.begin (), p.bag.end (),
            [&] (const BagItem& b) { return b.rowid == action.rowid; });
        if (it == p.bag.end ())
          return false;

        const std::string newItemId = it->itemId;
        const ItemDef* def = LookupItem (newItemId);
        if (def == nullptr || def->slot.empty () || def->slot != action.slot)
          return false;

        /* Displace whatever currently occupies the slot back to the bag,
           subtracting its bonuses first.  */
        auto occ = p.equipped.find (action.slot);
        if (occ != p.equipped.end ())
          {
            const ItemDef* oldDef = LookupItem (occ->second.itemId);
            if (oldDef != nullptr)
              ApplyItemBonuses (p.stats, *oldDef, -1);
            p.bag.push_back ({occ->second.rowid, occ->second.itemId});
            p.equipped.erase (occ);
          }

        /* Remove the new item from the bag and equip it.  */
        p.bag.erase (
          std::remove_if (p.bag.begin (), p.bag.end (),
            [&] (const BagItem& b) { return b.rowid == action.rowid; }),
          p.bag.end ());
        ApplyItemBonuses (p.stats, *def, +1);
        p.equipped[action.slot] = {action.rowid, newItemId};

        RecomputeMaxHp (p);
        validAction = true;
      }
      break;

    case Action::Type::Unequip:
      {
        /* Find which slot holds this rowid.  */
        std::string foundSlot;
        for (const auto& [slot, e] : p.equipped)
          if (e.rowid == action.rowid)
            {
              foundSlot = slot;
              break;
            }
        if (foundSlot.empty ())
          return false;

        auto occ = p.equipped.find (foundSlot);
        const ItemDef* oldDef = LookupItem (occ->second.itemId);
        if (oldDef != nullptr)
          ApplyItemBonuses (p.stats, *oldDef, -1);
        p.bag.push_back ({occ->second.rowid, occ->second.itemId});
        p.equipped.erase (occ);

        RecomputeMaxHp (p);
        validAction = true;
      }
      break;

    case Action::Type::Wait:
      validAction = true;
      break;

    case Action::Type::Travel:
      {
        /* Up to TRAVEL_MAX_STEPS plain steps in one direction (spec
           section 2e).  It never attacks: a first step into a monster or
           a participant is simply not applicable, like a blocked move.
           After each step it stops on a ground item or once something is
           in view; the monsters do not act in between.  (Gates need no
           rule of their own: they sit on the border, so the next step off
           one is never walkable.)  Draws no RNG.  */
        if (action.dx < -1 || action.dx > 1
            || action.dy < -1 || action.dy > 1
            || (action.dx == 0 && action.dy == 0))
          return false;

        for (int step = 0; step < TRAVEL_MAX_STEPS; step++)
          {
            const int nx = p.x + action.dx;
            const int ny = p.y + action.dy;
            /* In a duel the opponent's round-open tile is theirs for the
               whole round, exactly as for a bump: walking through it must
               not depend on whether they moved off it first.  */
            if (!IsWalkable (nx, ny, actor)
                  || (mode == Mode::Duel
                        && OpponentAtRoundOpen (nx, ny, actor) != -1))
              {
                if (step == 0)
                  return false;
                break;
              }
            p.x = nx;
            p.y = ny;
            /* Every tile crossed counts as stood on (chests).  */
            MarkVisited (actor);
            if (ItemAt (nx, ny) != nullptr || TravelInterrupted (actor))
              break;
          }
        validAction = true;
      }
      break;

    case Action::Type::Commit:
    case Action::Type::Reveal:
      /* Protocol entries, handled by the duel phase machine in
         ProcessAction; they never carry effects.  */
      return false;
    }

  return validAction;
}

void
DungeonGame::AdvanceTurn (const int actor)
{
  /* Round advance (spec §2): after the last active participant of the
     round, monsters act once; otherwise pass the turn along.  With one
     participant this reduces to "monsters act after the player".  */
  const int next = NextActiveAfter (actor);
  if (next == -1)
    {
      if (!gameOver)
        ProcessMonsterTurns ();
      const int first = FirstActive ();
      curTurn = first == -1 ? 0 : first;
    }
  else
    curTurn = next;
}

void
DungeonGame::ActivateDue ()
{
  /* A run that is already over admits nobody: with no one left active
     there is no turn for the joiner to take, and they were never on the
     board, so settlement treats them as never having entered.  */
  if (gameOver)
    return;

  const int pos = static_cast<int> (mergedLog.size ());
  for (size_t i = 0; i < players.size (); i++)
    {
      auto& p = players[i];
      if (!p.pending || p.absent || p.joinAt != pos)
        continue;

      /* The turn pointer is left alone: the joiner takes their first turn
         the next time the cycle passes their index, because FirstActive
         and NextActiveAfter skip only the inactive.  Late joiners sort
         after everyone already present, so that is before the monsters of
         the round that is open, or of the next one if it just closed.  */
      p.pending = false;
      PlacePlayer (i, p.entryDir, true);
      MarkVisited (i);
      SpawnReinforcements ();
    }
}

void
DungeonGame::SpawnReinforcements ()
{
  /* A seat filled mid-run brings its share of the population with it
     (ENGINE_BATCH item 18): the difference between the scaled counts for
     everyone who has walked in so far and for one fewer, so a party that
     filled up one by one ends with exactly the count it would have
     spawned with together.  They are drawn from the game stream like the
     opening spawn, never on a living monster and never within Manhattan
     5 of anyone active, so nobody, the newcomer included, finds one at
     their elbow.  Co-op only: a join in progress is co-op only.  */
  if (fog || mode != Mode::Coop)
    return;

  int entered = 0;
  for (const auto& p : players)
    if (!p.pending)
      ++entered;
  const int extra = ScaledMonsterCount (depth, entered)
                      - ScaledMonsterCount (depth, entered - 1);

  std::vector<std::pair<int, int>> occupied;
  for (const auto& m : monsters)
    if (m.alive)
      occupied.push_back ({m.x, m.y});
  auto nearSomeone = [this] (const int x, const int y)
    {
      for (size_t j = 0; j < players.size (); j++)
        if (IsActive (j) && ManhattanDist (x, y, players[j].x,
                                           players[j].y) < 5)
          return true;
      return false;
    };

  for (auto& m : SpawnMonsters (dungeon, depth, rng, extra, occupied,
                                nearSomeone))
    monsters.push_back (std::move (m));
}

void
DungeonGame::MarkAbsent (const int i)
{
  if (i < 0 || i >= static_cast<int> (players.size ()))
    return;

  /* A participant still waiting to walk in (spec section 12) is simply
     cancelled: they never reach the board, so there is no turn to pass
     on and no one to take off it.  */
  if (players[i].pending)
    {
      players[i].absent = true;
      return;
    }

  if (!IsActive (i))
    return;
  players[i].absent = true;

  if (FirstActive () == -1)
    {
      gameOver = true;
      return;
    }

  /* A duellist who stalls rather than revealing is resolved exactly like
     one who vanished: they are absent, so at most one participant is
     left and the other wins (pvp spec section 7).  */
  CheckDuelEnd ();
  if (gameOver)
    return;

  /* Pass the turn along if it was theirs: same advance as a completed
     action, without logging anything.  */
  if (curTurn == i)
    {
      const int next = NextActiveAfter (i);
      if (next == -1)
        {
          ProcessMonsterTurns ();
          const int first = FirstActive ();
          curTurn = first == -1 ? 0 : first;
        }
      else
        curTurn = next;
    }
}

std::vector<LoadoutEntry>
DungeonGame::GetFinalInventory (const int i) const
{
  std::vector<LoadoutEntry> result;
  for (const auto& [slot, e] : players[i].equipped)
    result.push_back ({e.rowid, slot});
  for (const auto& b : players[i].bag)
    result.push_back ({b.rowid, "bag"});
  return result;
}

/* ************************************************************************** */

void
DungeonGame::ProcessMonsterTurns ()
{
  for (auto& m : monsters)
    {
      if (!m.alive)
        continue;
      MonsterAct (m);
      if (gameOver)
        return;
    }
}

void
DungeonGame::MonsterAct (Monster& m)
{
  /* Check awareness: any active participant in range with line of sight
     (spec §4).  Iterate in canonical order with an early out.  */
  if (!m.awareOfPlayer)
    for (size_t i = 0; i < players.size (); i++)
      {
        if (!IsActive (i))
          continue;
        const auto& p = players[i];
        if (ManhattanDist (m.x, m.y, p.x, p.y) <= m.detectionRange
            && HasLineOfSight (m.x, m.y, p.x, p.y))
          {
            m.awareOfPlayer = true;
            break;
          }
      }

  if (!m.awareOfPlayer)
    {
      /* Random movement (25% chance to move).  */
      if (RandRange (rng, 1, 4) == 1)
        {
          const int dx = RandRange (rng, -1, 1);
          const int dy = RandRange (rng, -1, 1);
          const int nx = m.x + dx;
          const int ny = m.y + dy;

          if (nx >= 0 && nx < Dungeon::WIDTH
              && ny >= 0 && ny < Dungeon::HEIGHT
              && dungeon.GetTile (nx, ny) != Tile::Wall
              && PlayerAt (nx, ny) == -1
              && MonsterAt (nx, ny) == nullptr)
            {
              m.x = nx;
              m.y = ny;
            }
        }
      return;
    }

  /* Monster is aware.  Target the nearest active participant by Manhattan
     distance, ties to the lower index (spec §4); recomputed every act.  */
  int target = -1;
  int targetDist = 0;
  for (size_t i = 0; i < players.size (); i++)
    {
      if (!IsActive (i))
        continue;
      const int d = ManhattanDist (m.x, m.y, players[i].x, players[i].y);
      if (target == -1 || d < targetDist)
        {
          target = i;
          targetDist = d;
        }
    }
  if (target == -1)
    return;  /* No active participants (defensive; caller stops on gameOver).  */

  auto& tp = players[target];

  /* If adjacent (including diagonal), attack.  */
  if (std::abs (m.x - tp.x) <= 1 && std::abs (m.y - tp.y) <= 1)
    {
      auto result = MonsterAttackPlayer (m.attack, m.critChance, tp.stats, rng);
      if (result.hit)
        {
          tp.hp -= result.damage;
          if (tp.hp <= 0)
            PlayerDied (target);
        }
      return;
    }

  /* Move toward the target (simple: pick the adjacent tile that minimizes
     Manhattan distance).  */
  int bestDist = targetDist;
  int bestX = m.x, bestY = m.y;

  for (int dx = -1; dx <= 1; dx++)
    for (int dy = -1; dy <= 1; dy++)
      {
        if (dx == 0 && dy == 0)
          continue;

        const int nx = m.x + dx;
        const int ny = m.y + dy;

        if (nx < 0 || nx >= Dungeon::WIDTH
            || ny < 0 || ny >= Dungeon::HEIGHT)
          continue;
        if (dungeon.GetTile (nx, ny) == Tile::Wall)
          continue;
        if (PlayerAt (nx, ny) != -1)
          continue;  /* Don't move onto a player - attack instead.  */
        if (MonsterAt (nx, ny) != nullptr)
          continue;

        const int d = ManhattanDist (nx, ny, tp.x, tp.y);
        if (d < bestDist)
          {
            bestDist = d;
            bestX = nx;
            bestY = ny;
          }
      }

  m.x = bestX;
  m.y = bestY;
}

/* ************************************************************************** */

std::string
DungeonGame::SerializeRng () const
{
  std::ostringstream oss;
  oss << rng;
  return oss.str ();
}

void
DungeonGame::RestoreRng (const std::string& data)
{
  std::istringstream iss (data);
  iss >> rng;
}

void
DungeonGame::SetState (const int px, const int py, const int hp,
                        const int maxHp, const int turns,
                        const int xp, const int gold, const int kills,
                        const bool over, const bool surv,
                        const std::string& gate)
{
  auto& p = players[0];
  p.x = px;
  p.y = py;
  p.hp = hp;
  p.maxHp = maxHp;
  turnCount = turns;
  p.totalXp = xp;
  p.totalGold = gold;
  p.totalKills = kills;
  gameOver = over;
  p.exited = surv;
  p.dead = over && !surv;
  p.exitGate = gate;
}

} // namespace rog
