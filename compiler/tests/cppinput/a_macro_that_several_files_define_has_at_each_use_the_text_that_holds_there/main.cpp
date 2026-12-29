// cppinput: a macro that a header defines and a later header defines anew has at each use the text of the line that C++ read
// last there: in the file that includes both, between the two and after them, through another macro's text and by another
// name, in a header that includes neither, under an #ifndef that the first header's decides, and in an #if line after a
// header that includes the first one again, which C++ skips (until 2026-12-29 the first text at every use, without a word).
#include "checks.h"
#include "settings.h"

static int before(int x) { return LIMIT * 100 + GRADE(x) * 10 + RATING(x); }
static int totalBefore() { return TOTAL; }
static char titleBefore() { return TITLE[0]; }

#include "strict.h"
#include "users.h"

static int after(int x) { return LIMIT * 100 + GRADE(x) * 10 + RATING(x); }
static int totalAfter() { return TOTAL; }
static char titleAfter() { return TITLE[0]; }

#undef LIMIT
#define LIMIT 9

static int own() { return LIMIT; }

#include "raised.h"
#include "other.h"

#if LEVEL > 2
static int levelRead() { return LEVEL * 10; }
#else
static int levelRead() { return -LEVEL; }
#endif

int main()
{
  if (before(1) != 411 || after(1) != 710)
    return 1;
  if (totalBefore() != 8 || totalAfter() != 120)
    return 2;
  if (titleBefore() != 'f' || titleAfter() != 's')
    return 3;
  if (limitOfChecks() != 4 || limitOfStrict() != 6 || limitOfSettings() != 11 || limitOfUsers() != 6 || own() != 9)
    return 4;
  if (gradeOfChecks(0) != 2 || gradeOfStrict(0) != 20 || gradeOfUsers(0) != 20)
    return 5;
  if (levelOfOther() != 3 || levelRead() != 30)
    return 6;
  return 0;
}
