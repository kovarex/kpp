/* cppinput: a quote or an apostrophe in a comment between the parentheses of a declaration macro's use (libpng's
   PNG_INTERNAL_FUNCTION) opens no literal where the conversion reads the use for the parse (blankForParse): the
   apostrophe in `/* the text's own *` `/` took the code after it for a literal, to the next apostrophe in the file, and the
   use's `)` was looked for past it. It is written as png_twice's, which holds no comment. */
#include <string.h>

#define PNG_FUNCTION(type, name, args, attributes) attributes type name args
#define PNG_INTERNAL_FUNCTION(type, name, args, attributes) extern PNG_FUNCTION(type, name, args, attributes)
#define PNG_EMPTY

PNG_INTERNAL_FUNCTION(int, png_length, (const char* text /* the text's own */), PNG_EMPTY);
PNG_INTERNAL_FUNCTION(int, png_twice, (int value), PNG_EMPTY);

int png_length(const char* text)
{
  return (int)strlen(text);
}

int png_twice(int value)
{
  return 2 * value; /* it's twice */
}

int main(void)
{
  return png_length("abc") + png_twice(1) == 5 ? 0 : 1;
}
