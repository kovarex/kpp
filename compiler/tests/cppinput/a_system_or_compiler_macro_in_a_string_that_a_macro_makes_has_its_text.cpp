// cppinput: a macro that hands its argument on to one which makes a string of it (`SPELL(PATH_MAX)`, the usual pair of
// macros around `#x`) gives the text of the macro that the argument names, as C++ has it, also of one that no converted
// file defines: a system header's (the overrides' system-macros-linux.txt), the compiler's and the build's (the
// predefines), and NULL, EOF, errno and <limits.h>'s, which need no list. `#x` alone gives the name. Until 2026-12-30
// the string was the macro's name in both, without a word: `"%" SPELL(PATH_MAX) "s"` was "%PATH_MAXs", no conversion of
// scanf's.
#include <climits>
#include <cerrno>
#include <cstdio>
#include <fakelib/fakelimits.h>

#define TEXT_OF(x) #x
#define SPELL(x) TEXT_OF(x)
#define COMPILER SPELL(__GNUC__) "." SPELL(__GNUC_MINOR__)
#define SCAN_FORMAT "%" SPELL(FAKE_PATH_MAX) "s"
#define LIMIT INT_MAX
#define CHECK_TEXT(x) SPELL(x) " failed"
#define NAMES_OF(X) X(FAKE_ENTRY) X(Plain)
#define NAME_TEXT(name) SPELL(name) ","

constexpr bool same(const char* a, const char* b)
{
  while (*a && *a == *b)
    ++a, ++b;
  return *a == *b;
}

int main()
{
  int failed = 0;
  failed += !same(SCAN_FORMAT, "%4096s");
  failed += !same(TEXT_OF(FAKE_PATH_MAX), "FAKE_PATH_MAX");
  failed += !same(COMPILER, "4.2");
  failed += !same(SPELL(TOOL_VERSION), "1.7-beta");
  failed += !same(SPELL(LIMIT), "2147483647");
  failed += !same(SPELL(FAKE_BIGGEST), "(9223372036854775807L)");
  failed += !same(CHECK_TEXT(pointer != NULL), "pointer != __null failed");
  failed += !same(CHECK_TEXT(getchar() == EOF), "getchar() == (-1) failed");
  failed += !same(CHECK_TEXT(errno == FAKE_ENTRY), "(*__errno_location ()) == 2 failed");
  failed += !same(CHECK_TEXT(size <= UCHAR_MAX), "size <= (127 * 2 + 1) failed");
  failed += !same(NAMES_OF(NAME_TEXT), "2,Plain,");
  failed += sizeof(SPELL(FAKE_PATH_MAX)) != 5;
  return failed;
}
