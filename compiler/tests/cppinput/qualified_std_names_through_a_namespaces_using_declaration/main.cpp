#include "value.h"

int main()
{
  int a = lib::widen(3);
  int b = lib::detail::twice(4);
  std::unique_ptr<int> c = lib::boxed(5);
  std::unique_ptr<int> d = lib::cxx::make_unique<int>(6);
  int e = lib::own(7);
  return a == 6 && b == 8 && *c == 5 && *d == 6 && e == 107 ? 0 : 1;
}
