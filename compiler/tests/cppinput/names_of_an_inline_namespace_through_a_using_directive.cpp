// The names of an inline namespace are its enclosing namespace's too, and a using-directive naming that one finds them
// ([namespace.def.general] 8): written qualified by the directive's namespace, as its own names are. OpenImageIO has all it
// declares in `namespace OpenImageIO { inline namespace v3_1 {`, and Blender's files `using namespace OIIO;`: until
// 2026-12-22 their ImageSpec, TypeDesc and ImageInput stayed bare, not declared, about 110 errors of kpp's check of
// Blender's conversion. And a name of an inline namespace of a namespace around the code (app::v7's Size) is before the
// directive's (Image::v2's).
#include "image.h"
#include "shapes.h"

using namespace IMG;

namespace app {
int Area(int width)
{
  Spec spec;
  spec.width = width;
  return Twice(spec.Area());
}

int OwnSize()
{
  return Size();
}
}

namespace {
using namespace Image::v1;

int Third()
{
  Tile tile;
  return Thrice(tile.side);
}
}

int main()
{
  Spec spec;
  return spec.Area() == 9 && app::Area(4) == 32 && app::OwnSize() == 50 && Size() == 1 && Third() == 18 ? 0 : 1;
}
