// cppinput: a program's own macros under names that the conversion writes as the game's, Windows' or the C library's
// macros: each keeps the program's meaning, in the header that defines it, in the files that read it and in the text of
// another macro. Until 2026-12-29 the conversion took such a name for the macro it knows: `LOG_DEBUG(x)` was `((void)0)`,
// `TEXT(x)` its argument, NEAR nothing. A macro that has the known one's text is that one (M_PI_2, FAILED), and so is one
// that C++ reads only where no other header has defined it (M_PI). A header may use the macros that the file including it
// has before it (base/uses.h), one read before them has the known one (base/before.h), and so has one that defines it again
// after an #undef line of another (base/format.h, base/scoped.h).
#include "base/before.h"
#include "base/format.h"
#include "base/macros.h"
#include "base/uses.h"

#define SPAN (FAR - NEAR)
#define BOTH(x) (LOG_DEBUG(x) + VOID)

ENUM(Side, Left, Right);

static const char* const title = TEXT("title");

static float clipped(float depth) { return depth < NEAR ? NEAR : depth > FAR ? FAR : depth; }

typedef long HRESULT;

int main()
{
  int count = 4;
  int seen = LOG_DEBUG(count + 1);
  LOG_ERROR(count);
  if (seen != 5 || BOTH(2) != 9 || logged != "debug;count;debug;")
    return 1;
  if (std::string(title) != "<title>" || RGB(1, 2, 3) != 123)
    return 2;
  if (clipped(0.0f) != 0.25f || clipped(200.0f) != 100.5f || SPAN != 100.25f)
    return 3;
  if ((int)Side::Left != 3 || (int)Side::Right != 4)
    return 4;
  if (M_PI_2 * 2 != 3.14159265358979323846 || M_PI < 3.1415 || !FAILED(-1) || FAILED(1))
    return 5;
  if (std::string(plainTitle()) != "plain" || std::string(_T("own")) != "<own>")
    return 6;
  if (depthOf(1) != 0.25f || depthOf(2) != 100.5f || twice(3) != 6)
    return 7;
  if (!broken(1) || broken(0) || firstOf("b", 1) != 'b' || firstOf("", 1) != 1)
    return 8;
#undef VOID
#define VOID 8
  return BOTH(2) == 10 ? 0 : 9;
}
