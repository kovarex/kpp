// cppinput: a qualified name `image::NAME` in a source file that says `using namespace lib::bke::image;` in namespace
// image (Blender's paint_image_3d.cc: `using namespace blender::bke::image;` in namespace
// blender::ed::sculpt_paint::image, and its `image::TileNumber`). Where image, as the file's translation unit has it,
// declares no NAME, C++ looks the name up in the namespaces that image's using-directives nominate ([namespace.qual] 2):
// `image::twice(v)` is bke::image's `int twice(int)`, outside the namespace too (`lib::ed::paint::image::twice(4)` in
// main), and so are `image::Tile` and `image::TileNumber`. The conversion removes the directive and writes them with
// bke::image's name. A name that image declares itself (halved) is its own, which C++ finds first. Until 2026-12-15 they
// were written as they were, and kpp found other.cpp's `double twice(double)` of image, which main.cpp's translation
// unit never reads: doubled(3) was 7 and twice(4) 10, silently, and image's Tile and TileNumber were not declared.
#include "thing.h"

int other_tile();

namespace lib {
namespace ed::paint::image {
using namespace lib::bke::image;

int halved(int v) { return v / 2; }

int doubled(int v) { return image::twice(v); }
image::TileNumber first_tile() { return image::Tile::number(); }
int own_halved(int v) { return image::halved(v); }
}  // namespace ed::paint::image
}  // namespace lib

int main()
{
  return lib::ed::paint::image::doubled(3) == 6 && lib::ed::paint::image::twice(4) == 8 &&
                 lib::ed::paint::image::first_tile() == 1001 && lib::ed::paint::image::own_halved(8) == 4 &&
                 other_tile() == 5
             ? 0
             : 1;
}
