// A source file's `static` functions and variables in a named namespace, and what an anonymous namespace inside one
// declares, are its own (design.md 15): written private in the namespace's block, where another file's names of the
// same spelling in that namespace do not clash with them. Until 2026-12-13 their `static` went and they were the
// program's, "defined twice" beside another file's (Blender: 1,081 functions, 657 of them its modifiers', and 173
// `static CLG_LogRef LOG`s).
namespace geo {

static int counter = 5;

static int helper(int x) { return x + counter; }

namespace {

struct Shape {
  int sides = 3;
};

int area(const Shape& s) { return s.sides * 10; }

}  // namespace

int measure() {
  Shape s;
  return helper(1) + area(s);
}

}  // namespace geo

int otherMeasure();

int main() {
  return geo::measure() == 36 && otherMeasure() == 502 ? 0 : 1;
}
