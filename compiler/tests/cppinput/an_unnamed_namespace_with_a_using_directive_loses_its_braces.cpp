// A source file's unnamed namespace that holds a using-directive loses its braces as any other: the directive goes, the
// names it finds are written qualified, and its declarations are the file's own, `private` (another file has a Side, a
// limit and an Own of its own). The code after it, in the namespace around it, finds the directive's names too, in a later
// block of that namespace as well ([namespace.unnamed] 1, [namespace.udir] 4), and so it does after an inline namespace's.
// OpenImageIO's formatspec.cpp says `namespace { using namespace pugi; ... }`, Blender's libocio_gpu_shader_binder.cc
// `using namespace OCIO_NAMESPACE;`: until 2026-12-22 the names after it stayed bare, 16 errors of kpp's check, and the
// namespace kept its braces, its names the program's; at a file's top level its declarations were `private` in it, a
// parse error.
#include "shapes.h"

namespace {
using namespace shapes;

int Side(const Square& s)
{
  return s.side;
}
const int limit = 4;
struct Own
{
  int x = 1;
};
}

int Outside(Square s)
{
  return Side(s) + Twice(s.side);
}

namespace app {
namespace {
using namespace std;
using namespace colors;

static Color Mixed(Color a, Color b)
{
  vector<int> parts = {int(a), int(b)};
  return Blend(a, Color(parts[1]));
}
}

Color Both()
{
  return Mixed(Red, Blue);
}
}

namespace app {
inline namespace v2 {
using namespace shapes;
}

int After(const string& text)
{
  Color c = Red;
  return int(Blend(c, c)) + Twice(int(text.size()));
}
}

int OthersSide();

int main()
{
  Own own;
  return Outside(Square()) == 9 && limit + own.x == 5 && app::Both() == colors::Color(3) && app::After("abc") == 7 && OthersSide() == 70 ? 0 : 1;
}
