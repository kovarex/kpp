/* The C side of c_gcc_packed_and_aligned_attributes.kpp: each struct's size, alignment and a member's offset as clang
   lays it out, and members written at clang's places. */
#include <stddef.h>
#include "c_gcc_packed_and_aligned_attributes.h"

#define SPEC_LAYOUT(n, T, m) \
  case 3 * n: return sizeof(T); \
  case 3 * n + 1: return _Alignof(T); \
  case 3 * n + 2: return offsetof(T, m);

unsigned long long spec_layout(int which)
{
  switch (which)
  {
    SPEC_LAYOUT(0, struct SpecAfterBrace, status)
    SPEC_LAYOUT(1, struct SpecAfterKeyword, size)
    SPEC_LAYOUT(2, SpecPackedTypedef, value)
    SPEC_LAYOUT(3, struct SpecPackedMember, after)
    SPEC_LAYOUT(4, struct SpecPackedFirstDeclarator, first)
    SPEC_LAYOUT(5, struct SpecPackedBeforeKeyword, after)
    SPEC_LAYOUT(6, struct SpecPackedAligned, status)
    SPEC_LAYOUT(7, struct SpecPackedKeepsMemberAlignment, tail)
    SPEC_LAYOUT(8, struct SpecAlignedAfterBrace, c)
    SPEC_LAYOUT(9, struct SpecPackedHoldsAligned, inner)
    SPEC_LAYOUT(10, struct SpecAlignedAfterKeyword, c)
    SPEC_LAYOUT(11, struct SpecAlignedWithoutValue, c)
    SPEC_LAYOUT(12, struct SpecAlignedFirstDeclarator, second)
    SPEC_LAYOUT(13, struct SpecAlignedBeforeKeyword, after)
    SPEC_LAYOUT(14, union SpecPackedUnion, x)
    SPEC_LAYOUT(15, union SpecAlignedUnion, c)
    SPEC_LAYOUT(16, struct SpecPackedBeforeDefinition, after)
    SPEC_LAYOUT(17, struct SpecInner, x)
    SPEC_LAYOUT(18, struct SpecPackedMemberOfAlignedType, inner)
    SPEC_LAYOUT(19, union SpecPackedUnionHoldsAligned, inner)
    SPEC_LAYOUT(20, struct SpecPackedHoldsAlignedArray, inner)
    default: return 0;
  }
}

void spec_fill(struct SpecPackedKeepsMemberAlignment* p, struct SpecPackedMember* q, struct SpecPackedAligned pair[2])
{
  p->kind = 1;
  p->status = 0x12345678;
  p->tail = 3;
  q->kind = 4;
  q->status = 0x7654321;
  q->after = 5;
  pair[1].kind = 6;
  pair[1].status = 0x1020304;
}

void spec_fill_aligned(struct SpecPackedHoldsAligned* h, struct SpecPackedMemberOfAlignedType* m,
                       struct SpecPackedHoldsAlignedArray* a)
{
  h->kind = 7;
  h->inner.c = 8;
  m->kind = 9;
  m->inner.c = 10;
  a->kind = 11;
  a->inner[1].c = 12;
}
