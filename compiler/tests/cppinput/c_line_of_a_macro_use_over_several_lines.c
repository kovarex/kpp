/* __LINE__ in a function-like macro's body is the line of its use's closing parenthesis, as clang's C has it (GCC's is
   the line of the macro's name): OpenSSL's tests print where a check failed, testutil.h's `#define TEST_info(...)
   test_info(__FILE__, __LINE__, __VA_ARGS__)`, and its C build is clang's. A macro that the body uses has the use's
   line too; a use written in an argument is a use of its own, and __LINE__ written there is its own line; an
   object-like macro's __LINE__ is the line of its name, a list after it on other lines or not (OpenSSL's
   `#define ERR_raise_data (ERR_new(), ERR_set_debug(OPENSSL_FILE, OPENSSL_LINE, OPENSSL_FUNC), ERR_set_error)`). A
   macro written out at its uses (written-out-macros.txt, as OpenSSL's tests list testutil's TEST_ macros) too. */
#include <stdio.h>

static int lines[16];
static int count = 0;

static int at(int line)
{
  lines[count++] = line;
  return line;
}
static int pair(int first, int second)
{
  at(first);
  return at(second);
}

#define AT() at(__LINE__)
#define AT_TEXT(text) at(__LINE__ + 0 * sizeof(text))
#define OUTER(text) AT_TEXT(text)
#define BOTH(value) pair(__LINE__, value)
#define AT_THEN (at(__LINE__), pair)
#define WRITTEN_OUT(text, value) pair(__LINE__ + 0 * sizeof(#text), value)

int main(void)
{
  AT();
  AT_TEXT(
    "two lines"
  );
  OUTER("three"
        "lines"
  );
  BOTH(
    __LINE__
  );
  BOTH(AT_TEXT(
    "an argument's use")
  );
  AT_THEN(
    1, 2);
  WRITTEN_OUT(several
    lines, 3
  );
  static const int expected[] = {33, 36, 39, 42, 41, 44, 45, 44, 46, 1, 2, 50, 3};
  int failed = count != (int)(sizeof(expected) / sizeof(expected[0]));
  for (int k = 0; k < count && !failed; ++k)
    if (lines[k] != expected[k])
    {
      printf("line %d where %d was expected (use %d)\n", lines[k], expected[k], k + 1);
      failed = 1;
    }
  return failed;
}
