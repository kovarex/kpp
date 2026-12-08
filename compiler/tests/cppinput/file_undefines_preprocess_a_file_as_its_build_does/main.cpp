// cppinput: a predefine of the conversion that a file's build lacks (overrides/file-undefines.txt: a -D flag of other
// targets of the program, Blender's WITH_TBB of Cycles' and blenlib's, which its quadriflow is built without) is
// undefined in that file, whose #if lines take the branch its build takes: other.cpp's lacking() returns 2. A header
// that only such files include is listed too, and converted without it (local.h); one that other files include as well
// (feature.h) has the program's members: its enums' Star and Turbo, its classes' `extra`, depth() and `spare`, which
// other.cpp's build does not see, are no difference there, the program having one of each. The converter took the
// program's predefines in every file: lacking() returned 1, and localValue() 10.
#include "feature.h"

int lacking();
int local();

int main()
{
#ifdef WITH_FEATURE
  int here = 1;
#else
  int here = 2;
#endif
  Settings settings;
  Box<int> box;
  bool members = settings.extra == 3 && Widget().depth() == 5 && box.spare == 7 && int(Mode::On) == 2;
  return here == 1 && lacking() == 2 && local() == 20 && Star == 2 && Count == 3 && members ? 0 : 1;
}
