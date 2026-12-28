// cppinput: the names of a using-directive's namespace appear at the level of the innermost namespace around both
// ([namespace.udir] 2), so that of two directives whose namespaces have a name the one of the inner level hides the
// other's, wherever they stand in the file, and a namespace's own declaration hides both. Until 2026-12-28 the first
// directive in the file was taken: app::first() was 110, silently. What tool's directive of a namespace beside it finds
// is at the global level, with the functions declared there: private using-declarations in tool name both, where tool
// has no function of the name.
#include <cstdio>

namespace outer
{
int pick(int) { return 1; }
struct Size { int value = 10; };
}

namespace app
{
namespace own
{
int pick(int) { return 2; }
struct Size { int value = 20; };
}
}

using namespace outer;
int before() { return pick(1) * 100 + Size().value; }

namespace app
{
using namespace own;
int first() { return pick(1) * 100 + Size().value; }
}

int near(int) { return 3; }
int hidden(int) { return 4; }
namespace beside
{
int near(double) { return 5; }
int hidden(double) { return 6; }
}

namespace tool
{
int hidden(char) { return 7; }
using namespace beside;
int second() { return near(1) * 10 + near(1.5); }
int third() { return hidden(1) * 10 + hidden(1.5); }
int (*pointer)(double) = near;
}

int main()
{
  if (before() != 110)
    return 1;
  if (app::first() != 220)
    return 2;
  if (tool::second() != 35)
    return 3;
  if (tool::third() != 77)
    return 4;
  return tool::pointer(1) == 5 ? 0 : 5;
}
