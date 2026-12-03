#ifndef ROG_FEATURES_HPP
#define ROG_FEATURES_HPP

#include <cstdint>

namespace rog
{

/**
 * Per-network feature switches (SPEC_chests.md section 7).  Like the
 * genesis flags, these are network parameters chosen by whoever deploys
 * the game: every node of one network must run with the same values, or
 * they disagree on state.  Each is an activation height, so a running
 * network can turn a layer on later without a genesis reset.
 */
struct Features
{

  /** Block from which chest anchors are written (layer 1, public chests).
      Negative = never.  Default: from genesis.  */
  int64_t chestsHeight = 0;

  bool
  ChestsActive (const uint64_t height) const
  {
    return chestsHeight >= 0 && height >= static_cast<uint64_t> (chestsHeight);
  }

};

} // namespace rog

#endif // ROG_FEATURES_HPP
