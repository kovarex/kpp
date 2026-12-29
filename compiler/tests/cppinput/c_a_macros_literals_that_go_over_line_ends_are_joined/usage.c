/* cppinput: C's macros as a_macros_literals_that_go_over_line_ends_are_joined.cpp has C++'s: a string literal that a `\` at
   a line's end continues on the next line is one text, where the conversion put a space between the two, without a word. */
#include <stdio.h>
#include <string.h>

#define USAGE "convert \
FILE"
#define SHOWN(a) (strcmp(shown(a), "[\
" a "\
]") == 0)
#define LETTER '\
x'
#define NUMBER 12\
34

static const char *together = "to\
gether";

static const char *shown(const char *text) { return *text == 'a' ? "[a]" : "[]"; }

int main(void)
{
  if (strcmp(USAGE, "convert FILE") != 0 || sizeof(USAGE) != 13)
    return 1;
  if (!SHOWN("a") || !SHOWN(""))
    return 2;
  if (LETTER != 'x' || NUMBER != 1234)
    return 3;
  printf("%s, %s\n", USAGE, together);
  return strcmp(together, "together") == 0 ? 0 : 4;
}
