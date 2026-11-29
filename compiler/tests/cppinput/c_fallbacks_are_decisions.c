/* A C library's fallback is a decision. A name that only fallbacks define (each #define of it taken only
   while it is undefined: after `#ifndef X`, or `!defined(X)` anywhere in an #if or #elif, at any depth) is
   no name of the library's, so an #if that tests it while nothing has defined it is an error unless the
   library's undefined.txt lists it: no header the C build reads defines it first, a C runtime's neither.
   trio's `#if defined(PREDEF_STANDARD_C99) && !defined(isascii)` `#define isascii(x) ((x) & 0x7F)` is
   such a fallback, which no C build takes (ctype.h defines isascii); the conversion took it. This case has
   no undefined.txt, so its conversion fails, naming each (cppinput: NAME.expected-errors.txt). */
#include <ctype.h>

#ifndef BUFFER_SIZE
#  define BUFFER_SIZE 256
#endif

#if defined(__STDC_VERSION__) && !defined(isascii)
#  define isascii(x) ((x) & 0x7F)
#endif

#ifndef VERBOSITY
#  ifdef _WIN32
#    define VERBOSITY 1
#  else
#    define VERBOSITY 2
#  endif
#endif

/* An option's default as trio writes its own (`#if !defined(TRIO_C99)` `# define TRIO_C99 1`): a fallback,
   though its #endif is the file's last directive. An #if of `!defined(X)` alone is a guard only when it holds
   the rest of the file (opus's entcode.h; c_include_guard_written_as_if_not_defined). */
#if !defined(STEP)
# define STEP 1
#endif

int main(void)
{
  char buffer[BUFFER_SIZE];
  buffer[0] = (char)(VERBOSITY * STEP);
  return isascii(buffer[0]) ? 0 : 1;
}
