// cppinput: an object macro whose text is an operation, an operator between two operands outside any brackets, is
// written out at its uses, as the preprocessor writes it, so that the operators around a use take its operands apart:
// `SUM * 3` of `#define SUM 1 + 2` is `1 + 2 * 3`, 7. The conversion made such a macro a constant, `const auto SUM = 1 +
// 2;`, one operand at each use: `SUM * 3` was 9, `20 - DIFFERENCE` 14 and `~FLAG_SHIFTED` 0xfffffffd where C++ has
// 0xfffffffc, silently (Cycles' BVH_FUNCTION_FEATURES, Blender's UI_TOOLBAR_WIDTH and R_SKIP_WRITE are such macros). One
// whose text names such a macro (TWICE_SUM, TOTAL) is written out too, with that macro's text in it, as a function-like
// macro's expansion is (AREA). So is a text that begins with its operator, whose first operand is before the use (DOZENS,
// Blender's sky_hosek.cpp `#define DEGREES *MATH_DEG_TO_RAD`; until 2026-12-22 `const auto DEGREES = *MATH_DEG_TO_RAD;`,
// "no built-in * takes double"). A sign before an operand and a template's angle brackets are no operation: NEGATIVE and
// BIGGEST stay constants.
#include "features.h"

template <typename T> struct Limits
{
  static constexpr T value = 100;
};

#define SUM 1 + 2
#define DIFFERENCE 10 - 4
#define TWICE_SUM (SUM * 2)
#define TOTAL SUM * 2
#define NEGATIVE -1
#define BIGGEST Limits<int>::value
#define BIGGEST_HALF Limits<int>::value / 2
#define AREA(w) (w * SUM)
#define DOZEN 12
#define DOZENS *DOZEN
#define BOX_OF_EGGS (2.5 DOZENS)

namespace scene {

int toolbar_pixels(int scale) { return TOOLBAR_WIDTH * scale; }

}  // namespace scene

struct Grid
{
#define CELLS 2 + 2
  static constexpr int capacity = CELLS * 2;
};

int traversal_features()
{
  int found = 0;
  if ((BVH_FUNCTION_FEATURES & BVH_POINTCLOUD) != 0)
    found += 1;
  if ((BVH_FUNCTION_FEATURES & BVH_HAIR) != 0)
    found += 2;
  return found;
}

int main()
{
  unsigned flags = 7;
  flags &= ~FLAG_SHIFTED;
  bool sums = SUM * 3 == 7 && 20 - DIFFERENCE == 6 && HEADER_SUM * 3 == 7 && TWICE_SUM == 5 && TOTAL == 5 && AREA(3) == 5;
  bool others = flags == 4 && NEGATIVE * 2 == -2 && BIGGEST == 100 && 200 / BIGGEST_HALF == 1 && Grid::capacity == 6 && BOX_OF_EGGS == 30;
  return sums && others && scene::toolbar_pixels(2) == 11 && traversal_features() == 3 ? 0 : 1;
}
