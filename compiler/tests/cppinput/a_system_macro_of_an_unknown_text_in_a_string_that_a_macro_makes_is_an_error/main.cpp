// cppinput: a string that C++ makes of the text of a system header's or the compiler's macro (`SPELL(PATH_MAX)`,
// a_system_or_compiler_macro_in_a_string_that_a_macro_makes_has_its_text) is an error of the conversion where nothing
// says that text: no list of the header's macros, no predefines. Until 2026-12-30 it was the macro's name, without a
// word.
#include <cstdio>
#include <climits>

#define TEXT_OF(x) #x
#define SPELL(x) TEXT_OF(x)
#define SCAN_FORMAT "%" SPELL(PATH_MAX) "s"

int main()
{
  std::printf("%s %s %s\n", SCAN_FORMAT, SPELL(__clang_major__), TEXT_OF(LONG_MAX));
  return 0;
}
