/* The C side of c_bit_fields_packed_by_gccs_attribute_match_c.kpp. */
#include "c_bit_fields_packed_by_gccs_attribute_match_c.h"

int specSizeOfPackedByAttribute(void)
{
  return (int)sizeof(struct SpecPackedByAttribute) * 100 + (int)_Alignof(struct SpecPackedByAttribute);
}

void specFillAttribute(struct SpecPackedByAttribute* object)
{
  object->kind = 200;
  object->low = 9;
  object->high = 0x2aaaaaaau;
  object->wide = 0x1234567890abcdefull;
  object->last = -5;
}

int specSameAttribute(const struct SpecPackedByAttribute* object)
{
  return object->kind == 100 && object->low == 6 && object->high == 0x15555555u && object->wide == 0x0fedcba987654321ull && object->last == 7;
}
