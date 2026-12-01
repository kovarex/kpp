/* A header converted once has, of the macros its code uses that its includers give it, the value each #include of it
   that C reads gives: the #define in force at that #include, of the file or of the files that include it. step.h has
   STEP 1, of main.c's first #include of it, as C skips the second (its guard); user.h UNIT 10, which units.c gives it
   through wrap.h; api.h no api_is_error macro, as pool.h's #include of it reads its guard's group no more. The previous
   converter gave step.h main.c's last #define of STEP, 2, and user.h no UNIT. */
#define STEP 1
#include "step.h"
#undef STEP
#define STEP 2
#include "step.h"

int ten(void);
int pool_size(void);
int api_version(void);
int api_is_error(int code);

int main(void)
{
  if (stepped(0) != 1 || STEP != 2)
    return 1;
  if (pool_size() != 4 || api_version() != 3 || !api_is_error(1))
    return 2;
  return ten() == 10 ? 0 : 3;
}
