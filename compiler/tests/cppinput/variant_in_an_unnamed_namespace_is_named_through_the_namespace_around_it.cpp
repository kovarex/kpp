// A std::variant member of a class in an unnamed namespace (Blender's geometry_nodes_caller_ui.cc and
// shader_nodes_inline.cc: `namespace blender::nodes { namespace { struct SocketValue { std::variant<...> value; }; } }`)
// is a union named through the namespaces around the unnamed one, as kpp names that one's classes (`::lib::Holder::
// ShapeVariant`), and so are the alternatives' types the union qualifies; at the top, where the unnamed namespace's
// classes are their file's private ones, through the global namespace (`::Mark::KindVariant`). Both were written with
// an empty name for the unnamed namespace, `::lib::::Holder` and `::::Mark`, a parse error that ended the check of
// each of those files (1,159 errors in the two).
#include <variant>

namespace lib {
namespace {
struct Circle {
  int radius = 1;
};

struct Square {
  int side = 2;
};

struct Holder {
  std::variant<Circle, Square> shape;

  int size() const
  {
    if (const auto *circle = std::get_if<Circle>(&shape)) {
      return circle->radius;
    }
    return std::get<Square>(shape).side;
  }
};
}  // namespace

int run()
{
  Holder holder;
  holder.shape = Square{5};
  Holder round;
  return holder.size() + round.size();
}
}  // namespace lib

namespace {
struct Dot {
  int at = 3;
};

struct Line {
  int length = 4;
};

struct Mark {
  std::variant<Dot, Line> kind;

  int measure() const
  {
    if (std::holds_alternative<Dot>(kind)) {
      return std::get<Dot>(kind).at;
    }
    return std::get<Line>(kind).length;
  }
};
}  // namespace

int main()
{
  Mark mark;
  mark.kind = Line{6};
  return lib::run() == 6 && mark.measure() == 6 ? 0 : 1;
}
