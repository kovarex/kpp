#include "kinds.h"

// In a namespace inside the one around both, C++ finds the directive's operators beside those of the one around.
namespace lib::deep
{
  using namespace shader;

  static int sum()
  {
    base::Vec a{7}, b{4};
    return (a - b).x * 10 + (-b).x;
  }
}

// An operator of the namespace itself hides both.
namespace lib::own
{
using namespace shader;

struct Mark
{
  int x = 9;
};
static Out& operator<<(Out& out, const Mark& mark) { return out << mark.x; }

static int marked()
{
  Out out;
  out << Line << Mark();
  return out.written;
}
}

int lib::nearer() { return deep::sum(); }
int lib::hidden() { return own::marked(); }
