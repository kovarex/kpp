inline int least(int a, int b) { return a < b ? a : b; }
inline int largest(int a, int b) { return -least NOT_A_MACRO(-a, -b); }
inline int clamped(int value)
{
  if UNLIKELY(value > 10) return 10;
  if UNLIKELY(value < 0)
    return 0;
  return value;
}
