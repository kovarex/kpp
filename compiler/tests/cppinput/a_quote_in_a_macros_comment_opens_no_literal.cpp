#include <cstring>
#include "quoted.h"

int main()
{
  if (std::strcmp(lib::Made::text(), "use-after-move") != 0)
    return 1;
  if (!std::is_same<lib::Made::After, int>::value || !std::is_same<lib::Made::Last, int>::value)
    return 2;
  if (First::f() + Second::f() != 2)
    return 3;
  // (a comment in a stringized argument is a space, as C replaces it)
  if (std::strcmp(STRINGIZED(f(1 /* it's one */, 2)), "f(1 , 2)") != 0)
    return 4;
  if (PLUS_ONE(2) != 3 || TENS(1 /* , */, 2) != 12 || WRAP(TENS(3 /* it's, */, 4)) != 34)
    return 5;
  return 0;
}
