// main.cpp configures step.h otherwise than the converter's one preprocessing of it, without FAST: refused, as the
// header's conversion, the same for every file, would differ from what C++ makes of it here (stepped adds 1), and so
// is main.cpp's use of STEP, which C++ has 2 here.
#define FAST
#include "step.h"

int main()
{
  return STEP == 2 && stepped(1) == 3 ? 0 : 1;
}
