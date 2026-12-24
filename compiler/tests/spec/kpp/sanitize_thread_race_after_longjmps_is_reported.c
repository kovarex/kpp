#include <setjmp.h>

static jmp_buf target;

/* 1 when the callback left by leave, as Lua's lua_pcall and lua_error do. */
int protect(void (*callback)(int), int value)
{
  if (setjmp(target))
    return 1;
  callback(value);
  return 0;
}

void leave(void) { longjmp(target, 1); }
