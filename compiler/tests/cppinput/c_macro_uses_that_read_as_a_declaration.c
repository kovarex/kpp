/* cppinput: a macro's use that writes whole definitions and has no `;`, and the uses of function-like macros after it,
   are no declaration. The parse reads `FIRST`, `LETTERS(apple)` and `STARTS(apple)` as one, of a function STARTS, which no
   file defines and nothing names after it: the conversion removed it as a declaration without use, with all that the
   three uses write, and only its report's counts said so. */
#define FIRST static const int first = 1; int first_value(void) { return first; }
#define LETTERS(name) static const int name##_letters = sizeof #name - 1; int name(void) { return name##_letters; }
#define STARTS(name) static const char name##_start = #name[0]; int name##_starts(int c) { return name##_start == c; }

FIRST
LETTERS(apple)
STARTS(apple)

struct basket
{
  int size;
};

int main(void)
{
  struct basket basket = {12};
  return first_value() + apple() + apple_starts('a') + basket.size == 19 ? 0 : 1;
}
