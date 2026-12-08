/* Integer constants that their braces' element cannot hold: OpenSSL's asn1_encode_test.c writes `ENCDEC_DATA(-1, -1)`,
   `{ 0xff, -1, 1 }, { 0xff, 1, -1 }`, for a struct of uint32_t members and for one of uint64_t members. C converts
   each value as an assignment would, -1 to the type's largest value; kpp's brace initialization, as C++'s, refuses a
   constant that its type cannot hold, so the conversion writes the conversion C makes, `(uint32_t)-1`. The constant's
   value is C's: ~0 is an int's -1, 0x80 an int's 128 for a signed char, 70000 an int's for an unsigned short,
   0xffffffff an unsigned int's for an int32_t, and a macro constant's is its text's, (-1) and (1u << 31). A constant
   that its type holds is left as it is: UINT32_MAX, 0x7fffffffL, 0xffff for an unsigned short, -128 for a signed char. */
#include <stdint.h>

#define ALL_ONES (-1)
#define TOP_BIT (1u << 31)

typedef struct
{
  int success;
  uint32_t test_uint32;
  uint32_t test_zuint32;
} uint32_data;

typedef struct
{
  int success;
  uint64_t test_uint64;
  uint64_t test_zuint64;
} uint64_data;

static uint32_data small[] = {
  { 0xff, UINT32_MAX, 1 }, { 0xff, 1, UINT32_MAX },
  { 0xff, -1, 1 }, { 0xff, 1, -1 },
  { 0xff, 0, 0x7fffffffL },
};

static uint64_data large[] = {
  { 0xff, -1, 1 }, { 0xff, 1, ALL_ONES },
  { 0xff, ~0, -(2) },
};

int main(void)
{
  signed char bytes[] = { 0x80, 0x7f, -128 };
  unsigned short shorts[] = { -1, 0xffff, 70000 };
  int32_t words[] = { TOP_BIT, 0x7fffffff, 0xffffffff };
  if (small[2].test_uint32 != 0xffffffffu || small[3].test_zuint32 != 0xffffffffu || small[4].test_zuint32 != 0x7fffffffu)
    return 1;
  if (large[0].test_uint64 != UINT64_MAX || large[1].test_zuint64 != UINT64_MAX || large[2].test_uint64 != UINT64_MAX ||
      large[2].test_zuint64 != UINT64_MAX - 1)
    return 2;
  if (bytes[0] != -128 || bytes[1] != 127 || bytes[2] != -128)
    return 3;
  if (shorts[0] != 65535 || shorts[1] != 65535 || shorts[2] != 4464)
    return 4;
  if (words[0] != INT32_MIN || words[1] != 0x7fffffff || words[2] != -1)
    return 5;
  return 0;
}
