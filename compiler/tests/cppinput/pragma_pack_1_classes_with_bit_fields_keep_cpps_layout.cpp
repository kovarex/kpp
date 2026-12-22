// cppinput: a class with bit fields under #pragma pack(1) is [[packed(1)]], as one without is, whose bit fields are at C++'s places on each platform: until 2026-12-22 it was [[packed]], whose bit fields have MSVC's units on Linux too, so it was 9 bytes there where C++'s is 6
#include <cstdint>

#pragma pack(push, 1)
struct Header
{
  uint8_t kind;
  uint32_t low : 4;
  uint32_t high : 30;
};
#pragma pack(pop)

template<int Size>
struct Number
{
  static constexpr int value = Size;
};

int main()
{
  Header header{1, 15, 0x20000001};
  if (header.kind != 1 || header.low != 15 || header.high != 0x20000001)
    return 1;
  constexpr int size = sizeof(long) == 4 ? 9 : 6; // (Windows' long has 4 bytes)
  return Number<sizeof(Header)>::value == size && sizeof(header) == size && alignof(Header) == 1 ? 0 : 2;
}
