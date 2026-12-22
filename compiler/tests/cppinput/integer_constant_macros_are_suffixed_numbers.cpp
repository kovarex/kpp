// cppinput: <stdint.h>'s macros of a constant (`UINT64_C(1)`) are the number with the suffix that they give it (`1ull`), a negative one's too; a program's own macro of such a name is expanded as it says
#include <cstdint>

#define UINT16_C(value) (value + 1)

template <typename T> int width(T) { return int(sizeof(T)) * (T(-1) < T(0) ? -1 : 1); }

bool get(const uint64_t* bits, uint32_t x) { return (bits[x >> 6] & (UINT64_C(1) << (uint64_t(x) & UINT64_C(63)))) != 0; }

int main()
{
  uint64_t bits[2] = {0, 0};
  bits[1] |= UINT64_C(1) << 40;
  if (!get(bits, 104) || get(bits, 103))
    return 1;
  if (width(UINT64_C(1)) != 8 || width(INT64_C(1)) != -8 || width(UINT32_C(1)) != 4 || width(INT32_C(1)) != -4)
    return 2;
  if (INT64_C(-5) * 1000000000 != -5000000000 || UINT64_C(0xFFFFFFFFFFFFFFFF) != ~UINT64_C(0))
    return 3;
  return UINT16_C(4) == 5 ? 0 : 4;
}
