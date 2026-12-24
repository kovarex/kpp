#include "once.h"

static int first_state = 1;

/* The same of a C file's own macro. */
#ifdef _WIN32
#  define FIRST_STATE 1
#else
#  define FIRST_STATE first_state
#endif

static ONCE once = ONCE_INIT;

int main(void)
{
  int state = FIRST_STATE;
  if (state != first_state || sizeof(once) < sizeof(long))
    return 1;
  switch (state)
  {
  case ONCE_DONE:
    return 0;
  default:
    return ONCE_DONE == 2 ? 0 : 2;
  }
}
