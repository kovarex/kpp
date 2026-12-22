/* A struct with bit fields packed by GCC's attribute (c_bit_fields_packed_by_gccs_attribute_match_c.kpp, c_bit_fields_packed_by_gccs_attribute_match_c.c). */
struct SpecPackedByAttribute
{
  unsigned char kind;
  unsigned int low : 4;
  unsigned int high : 30;
  unsigned long long wide : 61;
  signed char last;
} __attribute__((packed));

int specSizeOfPackedByAttribute(void);
void specFillAttribute(struct SpecPackedByAttribute* object);
int specSameAttribute(const struct SpecPackedByAttribute* object);
