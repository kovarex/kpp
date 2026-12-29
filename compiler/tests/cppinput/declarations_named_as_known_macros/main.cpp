// cppinput: a program's functions, classes, enumerators, variables and members under names that the conversion writes as the
// game's, Windows' or the C library's macros: C++ has no such macro where it reads these declarations, so that the names are
// the program's, in the header that declares them and in the files that C++ reads after it, whether they include it or not
// (base/uses.h). Until 2026-12-29 the conversion took each use for the macro it knows: `NEAR` was nothing, `LOG_DEBUG(1)`
// was `((void)0)`, `RGB(1, 2, 3)` Windows' colour.
#include "base/names.h"
#include "base/uses.h"

int LOG_DEBUG(int value) { return value * 2; }

static int side(Plane plane) { return plane == NEAR ? 1 : plane == FAR ? 2 : 0; }

static int kind(Kind of)
{
  switch (of)
  {
    case Kind::TEXT: return 1;
    case Kind::VOID: return 2;
    case Kind::ENUM: return 3;
    default: return of == Kind::FAILED ? 4 : 0;
  }
}

int main()
{
  RGB color(1, 2, 3);
  if (color.value + RGB(4, 5, 6).value != 579)
    return 1;
  if (side(NEAR) != 1 || side(FAR) != 2 || NEAR + FAR != 7)
    return 2;
  if (kind(Kind::TEXT) != 1 || kind(Kind::VOID) != 2 || kind(Kind::ENUM) != 3 || kind(Kind::FAILED) != 4)
    return 3;
  if (M_PI * 2 != 6.5)
    return 4;
  Range range = {4, {5, 6}};
  range.CALLBACK[0] += range.WINAPI;
  if (range.LOG_INFO(1) != 5 || range.CALLBACK[0] != 9 || LOG_DATA::count != 5)
    return 5;
  if (isNear(NEAR) != 1 || isNear(FAR) != 0 || gray(2).value != 222 || GetMonitorInfo(4).size != 12)
    return 6;
  REFIID wide = 7;
  auto LOG_NOTICE = [&](int value) { return value + color.value; };
  return LOG_DEBUG(1) == 2 && LOG_NOTICE(1) == 124 && verify<int, 3>(4) == 7 && wide == 7 ? 0 : 7;
}
