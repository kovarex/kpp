/* For interop/c_header_inline_functions_take_structs_by_value_in_a_build_of_modules.kpp: structs that C passes
   in one register, in two and in memory (the 16 bytes of Span in two on Linux, in memory on Windows). */
typedef struct Ratio { int num, den; } Ratio;
typedef struct Span { double low, high; } Span;
typedef struct Block { long long first, second, third; } Block;
static inline Ratio makeRatio(int num, int den)
{
  Ratio r = {num, den};
  return r;
}
static inline double valueOf(Ratio r)
{
  return r.num / (double)r.den;
}
static inline Ratio inverseOf(Ratio r)
{
  Ratio i = {r.den, r.num};
  return i;
}
static inline Span around(Ratio r, double by)
{
  Span s = {valueOf(r) - by, valueOf(r) + by};
  return s;
}
static inline double widthOf(Span s, signed char times, unsigned char plus)
{
  return (s.high - s.low) * times + plus;
}
static inline Block shifted(Block b, Ratio by)
{
  Block s = {b.first + by.num, b.second + by.den, b.third + by.num + by.den};
  return s;
}
static inline signed char smallest(Ratio r, signed char other)
{
  return r.num < r.den ? (signed char)r.num : other;
}
