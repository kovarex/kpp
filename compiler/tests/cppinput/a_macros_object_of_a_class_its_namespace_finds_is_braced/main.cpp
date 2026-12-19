// cppinput: an object a macro's expansion constructs by parentheses at namespace scope is written with braces when its
// class, named as C++ finds it from where it stands, is the program's and braces construct it as parentheses do: in the
// namespaces the expansion opens (gflags' DEFINE_string, `namespace fLS { ... static StringFlagDestructor
// d_##name(s_##name[0].s, s_##name[1].s); ... }`) and in those around the macro's use (COUNTED's Tally in namespace
// app). Until 2026-12-19 only a name written as the class's qualified name was found, and these stayed as C++ wrote them,
// which kpp reads as functions: "expected ')' after parameters (at '.')", 13 times in Blender's gflags and glog.
#include <cstdio>
#include "flags.h"

DEFINE_string(flagfile, "abc", "load flags from file")
DEFINE_string(fromenv, "de", "set flags from the environment")

namespace app
{
struct Slot
{
  int n;
};

class Tally
{
public:
  Tally(int *first, int *second) : first(first), second(second) {}
  int *first;
  int *second;
};
}

#define COUNTED(name) \
  Slot slots_##name[2]; \
  Tally tally_##name(&slots_##name[0].n, &slots_##name[1].n);

namespace app
{
COUNTED(items)
}

int main()
{
  app::slots_items[1].n = 7;
  printf("%s %s %d\n", fLS::FLAGS_flagfile.c_str(), fLS::FLAGS_fromenv.c_str(), *app::tally_items.second);
  return app::tally_items.first == &app::slots_items[0].n ? 0 : 1;
}
