/* Structs and a union with bit fields under #pragma pack (c_packed_bit_fields_match_c.kpp, c_packed_bit_fields_match_c.c). */
#pragma pack(push, 2)
struct SpecUnderPack2
{
  unsigned char first : 5;
  unsigned long long wide : 62;
  int number : 27;
  short tail;
};
union SpecUnionUnderPack2
{
  unsigned int small : 9;
  unsigned int large : 17;
};
#pragma pack(pop)

#pragma pack(push, 16)
struct SpecUnderPack16
{
  unsigned short a : 11, b : 11, c : 11;
};
#pragma pack(pop)

int specSizes(int which);
void specFillPack2(struct SpecUnderPack2* object);
void specFillPack16(struct SpecUnderPack16* object);
int specSamePack2(const struct SpecUnderPack2* object);
int specSamePack16(const struct SpecUnderPack16* object);
