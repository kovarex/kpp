// cppinput: a C++ conversion whose overrides have its system headers (system-macros-PLATFORM.txt, the format of a C
// library's: what an #include of each defines as the build finds it) takes the #if branches its build takes after an
// #include of one: a version a function-like macro of the header makes (Blender's Cycles: Embree's `RTC_VERSION >= 40400`),
// a macro the header defines (X11's X_HAVE_UTF8_STRING), and __has_include of a header the build finds or does not. The
// converter read no header it did not convert: each such macro was undefined, and the branches the older interface's,
// a silent wrong answer, and __has_include named only some standard headers.

#ifdef FAKELIB_VERSION
static int before() { return 1; }
#else
static int before() { return 0; } // (before the #include, the header's macros are not there, as in the build)
#endif

#include <fakelib/version.h>

#if FAKELIB_VERSION >= FAKELIB_MAKE_VERSION(4, 4)
static int api() { return 4; }
#else
static int api() { return 3; }
#endif

#ifdef FAKELIB_HAS_UTF8
static int text_input() { return 8; }
#else
static int text_input() { return 1; }
#endif

#if __has_include(<fakelib/version.h>) && !__has_include(<fakelib/windows_only.h>)
static int found() { return 1; }
#else
static int found() { return 0; }
#endif

int main() { return before() == 0 && api() == 4 && text_input() == 8 && found() == 1 ? 0 : 1; }
