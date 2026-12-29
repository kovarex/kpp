// A namespace has the library's functions of a name by `using std::max;` beside its own, and so has what a using-directive or a
// using-declaration of that namespace finds and a name written with the namespace. Until 2026-12-29 a call of the library's there was the
// namespace's own, silently: `lib::max(1.5, 2.5)` 102 for 2.5.
#include "lib.h"
#include "jet.h"
#include <vector>

int direct();
int main()
{
  std::vector<int> v = {1, 3, 5};
  if (lib::max(3, 4) != 104 || lib::max(1.5, 2.5) != 2.5 || ::lib::max(1.5f, 2.5f) != 2.5f)
    return 1;
  if (lib::lower_bound(1) != 8 || lib::lower_bound(v.begin(), v.end(), 3) - v.begin() != 1)
    return 2;
  if (short_name::max(1.5, 2.5) != 2.5 || lib::in::max(1.5, 2.5) != 2.5 || lib::in::max(1, 2) != 102)
    return 3;
  {
    using lib::max;
    if (max(3, 4) != 104 || max(1.5, 2.5) != 2.5)
      return 4;
  }
  if (lib::Box{{-3}}.reach() != 22.5)
    return 5;
  jets::Jet j(16.0);
  if (jets::norm(-4.0) != 2 || jets::norm(j).a != 2005 || jets::root(25.0) != 5 || jets::root(j).a != 2004)
    return 6;
  return direct();
}
