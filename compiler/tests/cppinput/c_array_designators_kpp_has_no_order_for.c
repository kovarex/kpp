/* Array designators the conversion has no kpp for, as kpp's braces give an array its elements in order: elements out of
   their places, one that leaves the elements before it to C's zeroes, and those whose index the conversion does not read:
   an expression, not an integer written as one or an enumerator, an enumerator counted on from a macro's (curl.h's
   CURLoption is CURLOPT(...) uses, enumerators that the parse does not see), a name that a function's enumeration gives
   (C scopes it to its block), and an enumerator's name that a macro takes after it (C reads `[0]`, the enumerator's 1
   would be the place). And one among values that may run on into an element's members, C's brace elision: `1` is the
   first pair's x, and `[1] = 3, 4` the second pair, not the first's y and the second's x. */
enum Letter
{
  A,
  B,
  C
};

static const int reversed[3] = { [C] = 3, [B] = 2, [A] = 1 };
static const int gap[4] = { [2] = 1 };
static const int computed[3] = { [1 + 1] = 5 };
#define LETTERS(x) x##_D, x##_E
enum Generated { LETTERS(G), G_F };
static const int afterMacro[3] = { [G_F] = 6 };

enum Scoped { FIRST, SECOND };
static const int scoped[2] = { [FIRST] = 1, [SECOND] = 2 };

int local(void)
{
  enum Shadow { SECOND = 5 };
  return SECOND;
}

enum Counted { NONE, ONE };
#define ONE 0
static const int byMacro[2] = { 5, [ONE] = 1 };

typedef struct
{
  int x;
  int y;
} Pair;

static const Pair pairs[2] = { 1, [1] = 3, 4 };

int main(void)
{
  return reversed[0] + gap[2] + computed[2] - afterMacro[2] + scoped[1] + local() + byMacro[1] + pairs[1].y - 1;
}
