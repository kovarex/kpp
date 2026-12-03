/* main.c gives LEVEL before level.h, whose default C skips here: LEVEL stays 0. The converter preprocessed level.h
   once, without LEVEL, and main.c's #if lines went on with the header's 1: level_chosen returned 1, and so did this
   program. user.h includes level.h, whose #include C skips here, as main.c included it before: LEVEL stays 0 after
   it too, where user.h preprocessed alone has level.h's 1, which main.c went on with. */
#define LEVEL 0
#include "level.h"
#include "user.h"
#if LEVEL == 0
static int level_chosen(void)
{
  return 0;
}
#else
static int level_chosen(void)
{
  return 1;
}
#endif
#include "a.h"
#include "b.h"
#include "half.h"
#define HALF_MORE
#include "half.h"
#define NO_DEFAULT_CALLBACK
#define WANT_PROTOTYPES
#include "callbacks.h"

int helper_callback(void);

int a_value(void)
{
  return 1;
}

int b_value(void)
{
  return 2;
}

int half_value(void)
{
  return HALF_BASE + 5;
}

int main(void)
{
  if (LEVEL != 0 || level_chosen() != 0)
    return 1;
  if (helper_level() != 1)
    return 2;
  if (a_value() + b_value() != 3 || half_value() != 15 || user_value() != 1)
    return 3;
  if (prototype_value() != 4 || helper_callback() != 7)
    return 4;
  return 0;
}

static int prototype_value(void)
{
  return 4;
}
