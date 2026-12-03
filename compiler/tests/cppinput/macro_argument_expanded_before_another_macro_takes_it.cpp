// A macro's argument that its body passes on to another macro, which stringizes or pastes it: C++ puts the argument
// in with its macros expanded ([cpp.subst] 1), so `STR(VERSION)` through `#define STR(x) STR2(x)` is "3" and
// `CAT(load, MODULE)` through `#define CAT(a, b) CAT2(a, b)` is load2. The conversion put in the argument as it is
// spelled: "VERSION", a silent wrong string, and loadMODULE. An argument that the macro naming it stringizes or
// pastes itself is its spelling, as in C++.
#define CAT2(a, b) a##b
#define CAT(a, b) CAT2(a, b)
#define STR2(x) #x
#define STR(x) STR2(x)
#define MODULE 2
#define VERSION 3

int load2() { return 7; }
int loadMODULE() { return 1; }

bool same(const char* a, const char* b)
{
  while (*a != 0 && *a == *b)
  {
    ++a;
    ++b;
  }
  return *a == *b;
}

int main()
{
  if (!same(STR(VERSION), "3") || !same(STR(MODULE), "2") || !same(STR2(VERSION), "VERSION"))
    return 1;
  if (CAT(load, MODULE)() != 7 || CAT2(load, MODULE)() != 1)
    return 2;
  return 0;
}
