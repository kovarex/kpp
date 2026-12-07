// cppinput: an include that names a file of the conversion by its path ("util/windows.h", as Blender's include tree
// writes each of Cycles' includes, "intern/cycles/util/windows.h") is that file, whatever C header has its name: until
// 2026-12-07 it was imported as Windows' windows.h, by its name, and on Linux Blender's whole C import failed.
#include "util/windows.h"

int main()
{
  return windowsHelper() == 7 ? 0 : 1;
}
