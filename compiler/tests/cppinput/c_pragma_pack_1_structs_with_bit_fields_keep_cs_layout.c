/* cppinput: C's struct with bit fields under #pragma pack(1) is [[packed(1)]], whose bit fields are at C's places on each platform; one without bit fields is [[packed]], as GCC's packed attribute is written. Until 2026-12-22 the first was [[packed]] too, whose bit fields have MSVC's units on Linux: 9 bytes there where C's has 6 */
#pragma pack(push, 1)
struct Header
{
  unsigned char kind;
  unsigned low : 4;
  unsigned high : 30;
};
struct Plain
{
  unsigned char kind;
  unsigned value;
};
#pragma pack(pop)

int main(void)
{
  struct Header header = {1, 15, 0x20000001};
  struct Plain plain = {1, 2};
  int size = sizeof(long) == 4 ? 9 : 6; /* (Windows' long has 4 bytes) */
  if (header.kind != 1 || header.low != 15 || header.high != 0x20000001 || plain.value != 2)
    return 1;
  return (int)sizeof(header) == size && sizeof(plain) == 5 ? 0 : 2;
}
