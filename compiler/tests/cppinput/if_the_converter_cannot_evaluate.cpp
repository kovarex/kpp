// cppinput: an #if or #elif the converter cannot evaluate as the compilers do is an error naming it, as its
// branch would be a guess (NAME.expected-errors.txt): a character constant past '\x7f', a char's value, -1
// where char is signed (x86-64's) and 255 where it is unsigned (Linux's arm64); a header that a macro names in
// __has_include, which the converter does not look up; a wide character constant. An operand that && || or ?:
// does not evaluate is no error (if_arithmetic_as_c_computes_it.cpp).
#define HEADER <stdio.h>

#if '\xff' < 0
int signedChar = 1;
#endif

#if __has_include(HEADER)
int header = 1;
#endif

#if L'a' == 97
int wide = 1;
#endif

#if 0 && '\xff' < 0
int skipped = 1;
#endif

int main()
{
  return 0;
}
