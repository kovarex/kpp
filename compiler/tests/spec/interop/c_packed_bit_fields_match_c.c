/* The C side of c_packed_bit_fields_match_c.kpp: the sizes and alignments C gives the structs, fields C writes for kpp to
   read, and fields kpp wrote for C to compare. */
#include "c_packed_bit_fields_match_c.h"

int specSizes(int which)
{
  switch (which)
  {
    case 0: return (int)sizeof(struct SpecPackedByAttribute) * 100 + (int)_Alignof(struct SpecPackedByAttribute);
    case 1: return (int)sizeof(struct SpecUnderPack2) * 100 + (int)_Alignof(struct SpecUnderPack2);
    case 2: return (int)sizeof(union SpecUnionUnderPack2) * 100 + (int)_Alignof(union SpecUnionUnderPack2);
    default: return (int)sizeof(struct SpecUnderPack16) * 100 + (int)_Alignof(struct SpecUnderPack16);
  }
}

void specFillAttribute(struct SpecPackedByAttribute* object)
{
  object->kind = 200;
  object->low = 9;
  object->high = 0x2aaaaaaau;
  object->wide = 0x1234567890abcdefull;
  object->last = -5;
}

void specFillPack2(struct SpecUnderPack2* object)
{
  object->first = 21;
  object->wide = 0x3edcba9876543210ull;
  object->number = -12345678;
  object->tail = -321;
}

void specFillPack16(struct SpecUnderPack16* object)
{
  object->a = 1025;
  object->b = 2046;
  object->c = 1337;
}

int specSameAttribute(const struct SpecPackedByAttribute* object)
{
  return object->kind == 100 && object->low == 6 && object->high == 0x15555555u && object->wide == 0x0fedcba987654321ull && object->last == 7;
}

int specSamePack2(const struct SpecUnderPack2* object)
{
  return object->first == 10 && object->wide == 0x123456789abcdef0ull && object->number == 7654321 && object->tail == 99;
}

int specSamePack16(const struct SpecUnderPack16* object)
{
  return object->a == 2047 && object->b == 1 && object->c == 1024;
}
