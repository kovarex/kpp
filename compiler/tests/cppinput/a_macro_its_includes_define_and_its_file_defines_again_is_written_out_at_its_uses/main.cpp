// cppinput: an object-like macro that the file #undefs and defines again, which its includes define (limits.h's LIMIT
// and STEP), has two texts in the file, its includes' before the #undef and its own after it, as the preprocessor
// replaces each use: it is written out at its uses. LIMIT, which resized_limit() defines again, was that function's
// constant, so that limit_after() read the header's 4 where C++ has 8, and since a macro constant is the rest of its
// file's, the file's constant in the code before resized_limit() too, so that first_limit() read 8 where C++ has 4.
// STEP, defined again at the file's scope, was a constant of the file beside the header's, which step_before() read
// as 3 where C++ has 2. Silent each time. A header that does so (wide.h's WIDTH) leaves its includers its own text,
// and the files that include only its include that one's (other.cpp).
#include "wide.h"

int other_width();

static int first_limit() { return LIMIT; }

static int resized_limit()
{
#undef LIMIT
#define LIMIT 8
  return LIMIT;
}

static int limit_after() { return LIMIT; }

static int step_before() { return STEP; }
#undef STEP
#define STEP 3
static int step_after() { return STEP; }

static int main_width() { return WIDTH; }

int main()
{
  bool limits = first_limit() == 4 && resized_limit() == 8 && limit_after() == 8;
  bool steps = step_before() == 2 && step_after() == 3;
  bool widths = wide_width() == 20 && main_width() == 20 && other_width() == 10;
  return limits && steps && widths ? 0 : 1;
}
