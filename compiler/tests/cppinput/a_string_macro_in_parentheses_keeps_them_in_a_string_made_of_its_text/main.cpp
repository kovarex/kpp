// cppinput: a string macro whose text stands in parentheses (`("abcd")`) is written without them at its uses, but a
// string that a macro makes of its text (`SPELL(GREETING)`) has them, as C++'s has: also in a header that its includer
// gives the macro. Until 2026-12-30 that header's string had none, without a word.
#include <cstdio>

#define GREETING ("abcd")
#include "used.h"

static int here() { return length_of(SPELL(GREETING)) * 100 + int(sizeof(GREETING)); }

int main()
{
  std::printf("%d %d\n", here(), in_header());
  return here() == 1005 && in_header() == 1005 ? 0 : 1;
}
