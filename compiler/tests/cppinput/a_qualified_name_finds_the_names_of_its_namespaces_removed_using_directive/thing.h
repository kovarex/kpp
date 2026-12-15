#pragma once

namespace lib::bke::image {
using TileNumber = int;
inline int twice(int v) { return v * 2; }
inline int halved(int v) { return v / 4; }
struct Tile {
  static int number() { return 1001; }
};
}  // namespace lib::bke::image
