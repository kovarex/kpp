// A template's parameter is closer than the names a using-directive finds: a source file's directive goes, and the
// converter writes those names qualified, but `Traits` in a function template of parameter Traits is the parameter, its
// own name included. It was written lib::color::Traits, the class template the directive finds (Blender's
// paint_vertex.cc: `template<typename Color, typename Traits> Color vpaint_blend(...)` beside `using namespace
// blender::color;`). A file's alias renamed for its file is hidden by such a parameter too, and by a function's
// parameter (both were renamed with the alias, consistently).
namespace lib {
namespace color {
template<typename T> struct Traits {
  static constexpr int range = 255;
  using ValueType = unsigned char;
};
}  // namespace color
}  // namespace lib

namespace lib {
namespace paint {
using namespace lib::color;

using Scale = int;

struct FloatTraits {
  static constexpr int range = 1;
  using ValueType = float;
};

template<typename Color, typename Traits>
Color blend(const Color color, const typename Traits::ValueType alpha)
{
  using Value = typename Traits::ValueType;
  const Value value = alpha;
  return color + int(value) + Traits::range;
}

template<typename Scale> int scaled(Scale scale)
{
  return int(scale * 2);
}

int counted(int Scale)
{
  const int Traits = Scale - 2;
  return Traits;
}

int run()
{
  const Scale base = 1;
  return blend<int, FloatTraits>(base, 2.0f) + scaled<float>(1.5f) + counted(2);
}
}  // namespace paint
}  // namespace lib

int main()
{
  return lib::paint::run() == 7 ? 0 : 1;
}
