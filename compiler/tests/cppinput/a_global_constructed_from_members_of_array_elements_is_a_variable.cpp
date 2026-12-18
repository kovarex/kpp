// cppinput: a global constructed from members of array elements, `T x(a[0].s, a[1].s)`, is a variable, as in C++,
// where an unnamed parameter's bounds end it (`f(Cell[4], int)`) and an expression goes on after them: glog's and
// gflags' DEFINE_string writes `static StringFlagDestructor d_vmodule(s_vmodule[0].s, s_vmodule[1].s);` in namespace
// fLS. Until 2026-12-15 the conversion's parse took the parentheses for a function's parameters and lost at the `.`,
// "expected ')' after parameters", so the declarations stayed as C++ wrote them, which kpp reads as functions.
#include <cstdio>

struct Destructor
{
  Destructor(char *current, char *original) : current(current), original(original) {}
  char *current;
  char *original;
};

union Storage
{
  void *align;
  char s[16];
};

int count(Storage[2], int n);

namespace fLS
{
Storage s_flag[2];
Destructor d_flag(s_flag[0].s, s_flag[1].s);
}

Storage plain[2];
Destructor whole(plain[1].s, plain[0].s);

int count(Storage[2], int n)
{
  return n;
}

int main()
{
  printf("%d %d %d\n", int(fLS::d_flag.current == fLS::s_flag[0].s), int(whole.current == plain[1].s),
         count(plain, 2));
  return fLS::d_flag.original == fLS::s_flag[1].s && whole.original == plain[0].s ? 0 : 1;
}
