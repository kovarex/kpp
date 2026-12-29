// cppinput: a string macro in parentheses, or one whose text names a macro that another file defines, is an array of
// its characters for a sizeof and a template, as its literal is (until 2026-12-29 a pointer to them, whose size is 8,
// without a word)
#define BASE "base "
#include "names.h"
#define OWN ("own")

template <int Size>
static int length(const char (&)[Size]) { return Size; }

int main()
{
  if (labelSize() != 7 || suffixSize() != 5 || endingSize() != 5 || bothSize() != 10)
    return 1;
  if (sizeof(LABEL) != 7 || sizeof(SUFFIX) != 5 || sizeof(ENDING) != 5 || sizeof(BOTH) != 10 || sizeof(OWN) != 4)
    return 2;
  if (length(LABEL) != 7 || length(SUFFIX) != 5 || length(ENDING) != 5 || length(BOTH) != 10 || length(OWN) != 4)
    return 3;
  int sum = 0;
  for (char c : OWN)
    sum += c;
  return sum == 'o' + 'w' + 'n' && SUFFIX[1] == 'k' ? 0 : 4;
}
