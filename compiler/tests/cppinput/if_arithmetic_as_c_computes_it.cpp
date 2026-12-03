// cppinput: an #if computes as C's preprocessor does, in intmax_t and uintmax_t. A constant with a u in its
// suffix or past LLONG_MAX is unsigned, and so is what an operator makes of one by C's usual arithmetic
// conversions: curl's select.c tests `#if TIMEDIFF_T_MAX >= ULONG_MAX`, Linux's ULONG_MAX
// 18446744073709551615UL, which compares unsigned, false, and which the converter, computing in long long,
// answered true. An operand that && || or ?: does not evaluate is read but not computed (a division by 0
// there is no error), a macro is a name inside its own body (`#define SELF SELF`: 0), and 0b101 is binary.
#define TIME_LIMIT 0x7FFFFFFFFFFFFFFF
#define UNSIGNED_LONG_LIMIT 18446744073709551615UL
#define SELF SELF
#define WIDTH 0

#if TIME_LIMIT >= UNSIGNED_LONG_LIMIT
int wider = 1;
#else
int wider = 0;
#endif

#if (0u - 1) / 2 > 0 && -1 / 2 == 0 && (~0u >> 63) == 1 && (-8 >> 1) == -4 && (WIDTH ? 1u : -1) > 0
int unsignedArithmetic = 1;
#else
int unsignedArithmetic = 0;
#endif

#if WIDTH == 0 || 64 / WIDTH > 8
int division = 1;
#else
int division = 0;
#endif

#if WIDTH != 0 && (1 << (64 * WIDTH)) > 0
int shift = 1;
#else
int shift = 0;
#endif

#if WIDTH ? '\xff' : 2 == 2
int conditional = 1;
#else
int conditional = 0;
#endif

#if SELF
int self = 1;
#else
int self = 0;
#endif

#if 0b101 == 5 && 0B11u == 3
int binary = 1;
#else
int binary = 0;
#endif

int main()
{
  return wider == 0 && unsignedArithmetic == 1 && division == 1 && shift == 0 && conditional == 1 && self == 0 &&
      binary == 1 ? 0 : 1;
}
