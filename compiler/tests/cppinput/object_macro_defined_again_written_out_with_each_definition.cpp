// cppinput: an object macro the file defines more than once, each definition #undef'd after its uses and written out
// at them, is written out with the definition that holds at each use, in a function-like macro's argument too (Blender's
// GHOST_SystemWayland.cc: `#define LOG (&LOG_WL_POINTER)` and 23 more, each section's own). Only the last definition's
// uses were written out: the others' stayed `CLOG`, which named the file's pointer of that name, a silent wrong answer.
#include "logref.h"

static LogRef LOG_DEFAULT = {"default", 0};
static LogRef *CLOG = &LOG_DEFAULT;

static LogRef LOG_A = {"a", 0};
#define CLOG (&LOG_A)

static void a()
{
  LOG_NOTE(CLOG, 1);
  CLOG->count += 10;
}

#undef CLOG

static LogRef LOG_B = {"b", 0};
#define CLOG (&LOG_B)

static void b()
{
  LOG_NOTE(CLOG, 2);
  CLOG->count += 20;
}

#undef CLOG

static LogRef LOG_C = {"c", 0};
#define CLOG (&LOG_C)

static void c() { LOG_NOTE(CLOG, 3); }

#undef CLOG

int main()
{
  a();
  b();
  c();
  LOG_NOTE(CLOG, 4);
  return LOG_A.count == 11 && LOG_B.count == 22 && LOG_C.count == 3 && CLOG->count == 4 ? 0 : 1;
}
