namespace geo {

static int counter = 100;

static int helper(int x) { return x * 2 + counter; }

namespace {

struct Shape {
  int sides = 4;
};

int area(const Shape& s) { return s.sides * 100; }

}  // namespace

}  // namespace geo

int otherMeasure() {
  geo::Shape s;
  return geo::helper(1) + geo::area(s);
}
