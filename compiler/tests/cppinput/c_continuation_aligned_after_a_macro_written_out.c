/* Argument lines aligned under a call keep their alignment where the conversion writes a macro out before what they
   align to: they move by the macro's own change of length, counted as the merged conversion has it. zlib's
   `#define zmemcpy memcpy` moved the argument lines under inflate.c's `zmemcpy(state->head->extra + len, next,` 56
   columns to the right in the game's conversion, the length of the kpp:if and kpp:endif marks a conversion for
   several platforms writes around the macro's text, which the merge takes out, and curl's progress.c lines under
   its fprintf (curl_printf.h's `#define fprintf curl_mfprintf`) 65; a line that went past 130 columns so was broken
   in two. */
#include <stdio.h>
#include <string.h>

#define zmemcpy memcpy
#define add3 sum
#define format snprintf

static int sum(int a, int b, int c)
{
  return a + b + c;
}

int main(void)
{
  char from[8] = "abcdefg";
  char to[8] = {0};
  char text[40];
  int len = 2;
  zmemcpy(to + len, from,
          len + 1 > 3 ?
          3 : len + 1);
  int total = add3(1,
                   2,
                   3);
  format(text, sizeof(text), "at %d"
         " of %d",
         len, total);
  return strcmp(to + len, "abc") == 0 && strcmp(text, "at 2 of 6") == 0 ? 0 : 1;
}
