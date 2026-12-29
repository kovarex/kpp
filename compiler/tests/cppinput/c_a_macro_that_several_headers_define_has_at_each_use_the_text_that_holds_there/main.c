/* A macro that a header defines and a later header defines anew has at each use the text of the line that C read last there
   (until 2026-12-29 the first header's at every use, without a word). */
#include "checks.h"

static int before(int x) { return LIMIT * 100 + GRADE(x); }
static char titleBefore(void) { return TITLE[0]; }

#include "strict.h"

static int after(int x) { return LIMIT * 100 + GRADE(x); }
static char titleAfter(void) { return TITLE[0]; }

#undef LIMIT
#define LIMIT 9

static int own(void) { return LIMIT; }

int main(void)
{
  if (before(1) != 401 || after(1) != 610)
    return 1;
  if (titleBefore() != 'f' || titleAfter() != 's')
    return 2;
  if (limitOfChecks() != 4 || limitOfStrict() != 6 || own() != 9)
    return 3;
  return 0;
}
