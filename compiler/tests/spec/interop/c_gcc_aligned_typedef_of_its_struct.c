/* The C side of c_gcc_aligned_typedef_of_its_struct.kpp: each type's size, alignment and a member's offset as clang lays
   it out, and values written at clang's places. */
#include <stddef.h>
#include "c_gcc_aligned_typedef_of_its_struct.h"

#define SPEC_LAYOUT(n, T, offset) \
  case 3 * n: return sizeof(T); \
  case 3 * n + 1: return _Alignof(T); \
  case 3 * n + 2: return offset;

unsigned long long spec_layout(int which)
{
  switch (which)
  {
    SPEC_LAYOUT(0, SpecAlignedFloat128, offsetof(SpecAlignedFloat128, part[1]))
    SPEC_LAYOUT(1, struct SpecFloat128, offsetof(struct SpecFloat128, part[1]))
    SPEC_LAYOUT(2, SpecAlignedPair, offsetof(SpecAlignedPair, second))
    SPEC_LAYOUT(3, SpecAlignedWords, offsetof(SpecAlignedWords, words[3]))
    SPEC_LAYOUT(4, SpecJumpBuffer, offsetof(SpecJumpBuffer, xmm7))
    SPEC_LAYOUT(5, struct SpecHoldsAligned, offsetof(struct SpecHoldsAligned, value))
    SPEC_LAYOUT(6, spec_jmp_buf, 0)
  }
  return 0;
}

void spec_fill(SpecAlignedFloat128* value, spec_jmp_buf buffer, SpecAlignedWords* words, SpecJumpBuffer* jump)
{
  value->part[0] = 3;
  value->part[1] = 4;
  buffer[3].part[1] = 7;
  words->words[3] = 9;
  jump->xmm7.part[1] = 11;
}

unsigned long long spec_sum(const struct SpecFloat128* value) { return value->part[0] + value->part[1]; }
