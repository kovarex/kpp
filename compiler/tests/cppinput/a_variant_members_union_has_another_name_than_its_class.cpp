// cppinput: the union of a std::variant member is named after the member, `shape`'s ShapeVariant (design.md 13). A class
// around it of that name keeps it, and the union is ShapeVariant2: Blender's `struct ElemVariant { std::variant<BoolElem,
// FloatElem, ...> elem; ... };`. Until 2026-12-22 both had the name, and what the struct's own functions, and those that
// name its union, meant by ElemVariant was the union: "an ElemVariant does not convert to const ElemVariant&".
#include <optional>
#include <variant>

namespace shapes
{
struct Circle
{
  int radius = 1;
  operator bool() const { return radius != 0; }
};
struct Square
{
  int side = 2;
  operator bool() const { return side != 0; }
};

struct ShapeVariant
{
  std::variant<Circle, Square> shape;

  operator bool() const
  {
    return std::visit([](const auto& value) { return bool(value); }, this->shape);
  }
  void grow(const ShapeVariant& other)
  {
    if (std::holds_alternative<Circle>(other.shape))
      ++std::get<Circle>(shape).radius;
  }
  static ShapeVariant circle(int radius) { return ShapeVariant{Circle{radius}}; }
};

// (one whose member is named otherwise has the member's name as before)
struct Holder
{
  std::variant<Circle, Square> held;
};

std::optional<ShapeVariant> square(int side)
{
  if (side < 0)
    return std::nullopt;
  return ShapeVariant{Square{side}};
}
}

int main()
{
  shapes::ShapeVariant a = shapes::ShapeVariant::circle(4);
  a.grow(shapes::ShapeVariant{shapes::Circle{1}});
  if (!a || std::get<shapes::Circle>(a.shape).radius != 5)
    return 1;
  std::optional<shapes::ShapeVariant> b = shapes::square(3);
  if (!b || !std::holds_alternative<shapes::Square>(b->shape) || std::get<shapes::Square>(b->shape).side != 3)
    return 2;
  if (shapes::square(-1))
    return 3;
  shapes::Holder holder{shapes::Square{0}};
  return std::get<shapes::Square>(holder.held) ? 4 : 0;
}
