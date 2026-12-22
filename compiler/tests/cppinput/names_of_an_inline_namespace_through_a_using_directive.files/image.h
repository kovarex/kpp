#pragma once
// (OpenImageIO's shape: the current version's namespace is inline, an older one is not)
namespace Image {
inline namespace v2 { }
namespace v1 { }
}
namespace IMG = Image;

namespace Image { inline namespace v2 {
struct Spec
{
  int width = 3;
  int Area() const { return width * width; }
};
inline int Twice(int x) { return 2 * x; }
inline int Size() { return 1; }
inline namespace detail {
struct Tile
{
  int side = 6;
};
}
} }

namespace Image::v1 {
inline int Thrice(int x) { return 3 * x; }
}
