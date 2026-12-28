// cppinput: a using-directive's names are found after it alone. A private using-declaration in its place would be seen
// by the whole file in kpp, so where the file uses the name before the directive too, each block after it that takes
// the functions of both has using-declarations of them. Until 2026-12-28 every name after the directive was written
// with its namespace, and after() was 2220, silently.
#include <cstdio>

namespace lib { int pick(double) { return 2; } }
int pick(int) { return 1; }
int before() { return pick(1.5) * 10 + pick(1); }

using namespace lib;

#define PICK(value) pick(value)

int after()
{
  int sum = pick(1) * 1000 + pick(1.5) * 100;
  {
    int inner = PICK(1);
    sum += inner * 10;
  }
  return sum;
}
struct Holder
{
  int member() const { return pick(1) * 10 + pick(1.5); }
};
template<typename T> int dependent(T value) { return pick(value); }
int address()
{
  int (*pointer)(double) = pick;
  return pointer(1);
}

int main()
{
  if (before() != 11)
    return 1;
  if (after() != 1210)
    return 2;
  if (Holder().member() != 12 || dependent(1) != 1 || dependent(1.5) != 2)
    return 3;
  return address() == 2 ? 0 : 4;
}
