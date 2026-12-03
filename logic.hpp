#ifndef ROG_LOGIC_HPP
#define ROG_LOGIC_HPP

#include "statejson.hpp"

#include <gamechannel/channelgame.hpp>
#include <xayagame/sqlitestorage.hpp>

#include <json/json.h>

#include <functional>
#include <string>

namespace rog
{

/**
 * The game logic implementation for the roguelike GSP.
 * Extends ChannelGame to support game channels for dungeon exploration.
 */
class RoguelikeLogic : public xaya::ChannelGame
{

private:

  unsigned genesisHeight = 0;
  std::string genesisHash = "";
  std::string dungeonId = "";

  /** This network's feature switches (SPEC_chests.md section 7).  */
  Features features;

protected:

  void SetupSchema (xaya::SQLiteDatabase& db) override;

  void GetInitialStateBlock (unsigned& height,
                             std::string& hashHex) const override;
  void InitialiseState (xaya::SQLiteDatabase& db) override;

  void UpdateState (xaya::SQLiteDatabase& db,
                    const Json::Value& blockData) override;

  Json::Value GetStateAsJson (const xaya::SQLiteDatabase& db) override;

  const xaya::BoardRules& GetBoardRules () const override;

public:

  /**
   * Type for a callback that extracts custom JSON from the game state
   * through a StateJsonExtractor instance.
   */
  using StateCallback
      = std::function<Json::Value (const StateJsonExtractor& ext)>;

  RoguelikeLogic () = default;

  RoguelikeLogic (const RoguelikeLogic&) = delete;
  void operator= (const RoguelikeLogic&) = delete;

  /**
   * Sets the genesis block configuration.  If not called, defaults to
   * height 0 with an empty hash (accepts any block at height 0).
   */
  void SetGenesisBlock (unsigned height, const std::string& hashHex);

  /**
   * Sets the dungeon ID.  This uniquely identifies the game world instance.
   * Different dungeon IDs produce different starting worlds.
   * Used to seed segment 0 and included in game state for verification.
   */
  void SetDungeonId (const std::string& id);

  /**
   * Sets the network's feature switches.  Every node of one network must
   * use the same values, like the genesis block.
   */
  void SetFeatures (const Features& f) { features = f; }

  /** Returns the dungeon ID.  */
  const std::string& GetDungeonId () const { return dungeonId; }

  /**
   * Extracts custom JSON from the current game-state database using
   * the provided extractor callback.
   */
  Json::Value GetCustomStateData (xaya::Game& game, const StateCallback& cb);

  /* Expose the super-class variant as well, used for state hashing.  */
  using SQLiteGame::GetCustomStateData;

};

} // namespace rog

#endif // ROG_LOGIC_HPP
