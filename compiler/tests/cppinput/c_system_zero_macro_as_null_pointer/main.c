/* A system header's macro whose body is an integer 0, given to or compared with a pointer, which C takes for a null
   pointer constant (C11 6.3.2.3) and kpp, whose C import has the macro as an integer constant, does not ("an integer 0
   is no pointer: write nullptr"): X11's `#define None 0L`, which SDL3's X11 toolkit compares with a GC, a pointer
   (`if (data->ctx == None)`), and which X11 gives its XIDs, integers, too. The converter writes nullptr for it where it
   knows the other side is a pointer (an initializer, an assignment, a comparison either way round, a return value, an
   argument), and leaves it where that is an integer (Window, an XID). */
#include <stdio.h>
#if defined(__linux__)
#include <X11/X.h>
#endif

struct context
{
  int unused;
};

#if defined(__linux__)
typedef struct context *Context;

static int is_none(Context context)
{
  return context == None;
}

static Context none(void)
{
  return None;
}
#endif

int main(void)
{
  int failures = 0;
#if defined(__linux__)
  Context context = None;
  struct context made;
  Window window = None;
  if (!is_none(context) || None != context)
    failures++;
  context = &made;
  if (is_none(context))
    failures++;
  context = None;
  if (context != none() || window != 0)
    failures++;
  if (!is_none(None))
    failures++;
#endif
  printf("%d\n", failures);
  return failures;
}
