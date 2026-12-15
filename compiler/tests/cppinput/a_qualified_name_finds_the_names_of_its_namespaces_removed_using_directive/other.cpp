// Another translation unit's names of namespace lib::ed::paint::image, which main.cpp's never reads.
namespace lib::ed::paint::image {
inline double twice(double v) { return v * 2.5; }
using TileNumber = double;
}  // namespace lib::ed::paint::image

int other_tile() { return int(lib::ed::paint::image::twice(2.0)); }
