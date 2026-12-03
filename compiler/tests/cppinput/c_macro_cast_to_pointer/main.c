/* A macro constant whose expansion is a cast to a typedef's name, given to a pointer of another type: C types its use by
   its expansion, `((EGLContext) (0))`, a void*, which C converts to any object pointer, and kpp, as C++, only with a
   cast. SDL3's kmsdrm driver gives SDL_egl.h's EGL_NO_CONTEXT, `EGL_CAST(EGLContext,0)` as Khronos's headers have it,
   to an SDL_GLContext, a pointer to a struct. The parse reads the macro's name as a name it does not know; the
   converter types it by the cast in its expansion, to the library's typedef or to a system header's (glibc's timer_t, a
   void*), and writes the cast where the value goes to another pointer (an initializer, an argument, an assignment, a
   return value), none where it goes to its own type. */
#include <stdio.h>
#include "egl.h"
#if defined(__linux__)
#include <time.h>
#define NO_TIMER ((timer_t) (0))
#endif

typedef struct ContextState *Context;

static int is_none(Context context)
{
  return context ? 0 : 1;
}

static Context none(void)
{
  return EGL_NO_CONTEXT;
}

int main(void)
{
  int failures = 0;
  Context context = EGL_NO_CONTEXT;
  EGLContext same = EGL_NO_CONTEXT;
  failures += !is_none(context) + !is_none(EGL_NO_CONTEXT) + !is_none(none()) + (same ? 1 : 0);
  context = EGL_NO_CONTEXT;
  failures += !is_none(context);
#if defined(__linux__)
  timer_t timer = NO_TIMER;
  context = NO_TIMER;
  failures += !is_none(context) + (timer ? 1 : 0);
#endif
  printf("%d\n", failures);
  return failures;
}
