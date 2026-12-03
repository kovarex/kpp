/* GCC's and MSVC's noreturn through macros of it, kpp's [[noreturn]] at their uses, one text on both platforms: on a
   function of the file, on one given C's linkage, through a macro of the macro (STOP) and through a declaration macro's
   attributes (FUNCTION, as libpng's PNG_FUNCTION: c_libpng_declaration_macros), the macro's fallback of nothing beside
   it, which an #ifndef skips in the C build, as libpng's PNG_NORETURN's. The conversion dropped them with the
   attributes that say nothing of a layout until 2026-12-03, when libpng's png_error, [[noreturn]] in png.h's import,
   reached its end through png_default_error, written without it. checked and stopped end in such calls, as they could
   not without them. */
#include <stdlib.h>

#if defined(_MSC_VER)
#  define NORETURN __declspec(noreturn)
#elif defined(__GNUC__)
#  define NORETURN __attribute__((__noreturn__))
#endif
#ifndef NORETURN
#  define NORETURN
#endif
#define STOP NORETURN
#define FUNCTION(type, name, args, attributes) attributes type name args

static NORETURN void fail(int code)
{
  exit(code);
}

STOP void stop(int code)
{
  fail(code);
}

static FUNCTION(void, halt, (int code), NORETURN)
{
  stop(code);
}

int checked(int x)
{
  if (x > 0)
    return x;
  stop(3);
}

int stopped(int x)
{
  if (x > 0)
    return 2 * x;
  halt(4);
}

int main(void)
{
  return checked(1) + stopped(1) - 3;
}
