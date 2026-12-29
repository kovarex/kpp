// cppinput: C's isdigit(int), which <locale> and the streams declare with <cctype>, is a candidate beside the program's isdigit(char): a char's call is the program's, and an unsigned char's or an int's is C's, by a promotion (OpenImageIO's strutil.cpp). Until 2026-12-30 the conversion did not know that such a header declares it, and until 2026-12-29 all of them were the program's, silently
#include <cstdio>
#include <locale>

inline int isdigit(char c)
{
  return c >= '0' && c <= '9' ? 100 : 0;
}

namespace text
{
int toupper(char c) { return c + 1; }
}
using namespace text;

int main()
{
  const char plain = '7';
  const unsigned char byte = '7';
  const int number = '7';
  if (isdigit(plain) != 100)
    return 1;
  if (isdigit(byte) == 100 || !isdigit(byte) || isdigit(number) == 100 || !isdigit(number))
    return 2;
  if (toupper('a') != 'b' || toupper(int('a')) != 'A')
    return 3;
  printf("%d\n", isdigit(plain));
  return 0;
}
