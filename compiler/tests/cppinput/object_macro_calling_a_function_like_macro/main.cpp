// cppinput: an object-like macro whose text calls a function-like macro whose text calls a function is written out at
// its uses, where the preprocessor expands it, as one that calls the function itself is: each use calls it. Until
// 2026-12-08 `#define NEXT_ID NEXT_ID_FROM(0)` was `const auto NEXT_ID = (next_id() + (0));`, a constant that called
// next_id once, as the program started, which every use read, and FIRST_FREE_ID, another name for it, the same: Blender's
// libmv says `#define LG VLOG(1)`, glog's message to log into, a constant of one message (178 errors of kpp's check of
// Blender's conversion). One whose function-like macro's text is a constant's stays a constant (ID_LIMIT).
#include "ids.h"

int main()
{
  int a = NEXT_ID;
  int b = NEXT_ID;
  int c = FIRST_FREE_ID;
  int limit = ID_LIMIT;
  return a == 1 && b == 2 && c == 3 && limit == 32 ? 0 : 1;
}
