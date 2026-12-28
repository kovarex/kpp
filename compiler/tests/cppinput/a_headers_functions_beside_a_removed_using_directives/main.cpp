// The names of a header beside those that a source file's using-directive finds: the header's own function, global, and
// those of the header's directive, which stays. kpp has a file's private functions beside the global ones, but takes
// one of those only where no private one is as good, since C++ does so only where the file includes its declaration:
// here it does, and a private using-declaration of the global ones says it. A function's own directive is one beside
// the file's too.
#include "pick.h"
namespace lib { int pick(double) { return 2; } int near(double) { return 4; } }
namespace local { int near(int) { return 5; } }
using namespace lib;

int global = pick(1.5) * 100 + pick(1L) * 10 + pick('a');

int nearest()
{
  using namespace local;
  return near(1) * 10 + near(1.5);
}

int main()
{
  if (pick('a') != 1 || pick(1.5) != 2 || pick(1L) != 3)
    return 1;
  if (nearest() != 54 || near(1) != 4)
    return 2;
  int (*pointer)(char) = pick;
  return global == 231 && pointer('a') == 1 ? 0 : 3;
}
