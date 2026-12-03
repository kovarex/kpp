/* An #if line whose macros are no expressions of their own, read as C reads it: its macros written out first (C11
   6.10.1p4), then evaluated (IfEval::writeOutMacros). libpng's png.c checks its list of chunks so, with an X macro
   of operators: `#if 0 PNG_KNOWN_CHUNKS < 0`. The converter could not read such a line ("cannot evaluate"). */
#define LIST ITEM(A, 0) ITEM(B, 1) ITEM(C, 2)

/* the indexes in order: each `!= (index) || ((index)+1)`, false to the end */
#define ITEM(n, index) != (index) || ((index)+1)
#if 0 LIST < 0
int inOrder = 0;
#else
int inOrder = 1;
#endif
#undef ITEM

/* and out of order */
#define ITEM(n, index) != (index) || ((index)+2)
#if 0 LIST < 0
int outOfOrder = 1;
#else
int outOfOrder = 0;
#endif
#undef ITEM

/* names pasted from the list's, given to a function-like macro */
#define VALID(cn) ((cn) >= 65 && (cn) <= 90)
#define c_A 65
#define c_B 66
#define c_C 91
#define ITEM(n, index) !VALID(c_ ## n) ||
#if LIST 0
int someInvalid = 1;
#else
int someInvalid = 0;
#endif
#undef ITEM

/* an operator and its operand from a function-like macro */
#define GREATER(x) > (x)
#if 5 GREATER(3)
int greater = 1;
#else
int greater = 0;
#endif

/* a macro of itself (the name left is 0) beside an operator's macro */
#define SELF SELF + 1
#define EQUALS ==
#if SELF EQUALS 1
int self = 1;
#else
int self = 0;
#endif

/* variadic arguments written out before they are put in */
#define PLUS(x) + x
#define SUM(...) (0 __VA_ARGS__)
#if SUM(PLUS(1) PLUS(2)) == 3
int sum = 1;
#else
int sum = 0;
#endif

/* a macro whose body names a function-like macro the line's next words call */
#define TWICE_NAME TWICE
#define TWICE(x) (x * 2)
#if TWICE_NAME(3) == 6
int twice = 1;
#else
int twice = 0;
#endif

/* a name pasted, then compared through an operator's macro */
#define CAT(a, b) a ## b
#define TWELVE 12
#define LESS <
#if CAT(TWE, LVE) LESS 13
int pasted = 1;
#else
int pasted = 0;
#endif

int main(void)
{
  return inOrder + outOfOrder + someInvalid + greater + self + sum + twice + pasted == 8 ? 0 : 1;
}
