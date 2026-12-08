/* The address of a string literal's character given to a `char *`: OpenSSL's test_test.c `TEST_str_eq(p =
   &("123456"[1]), "23456")` of its `char *p`. C types a literal char[N], so that `&"123456"[1]` is a `char *`, through
   which the program must not write; kpp, as C++, types a literal const char[N], and the conversion casts as it casts a
   literal given to a `char *`: `(char*)(&("123456"[1]))` (until 2026-12-08: "a pointer (const char*) does not convert
   to char* without a cast"). */
#include <string.h>

int main(void)
{
  char *p;
  char *q = &"abcdef"[2];
  p = &("123456"[1]);
  if (strcmp(p, "23456") != 0)
    return 1;
  if (*q != 'c')
    return 2;
  return 0;
}
