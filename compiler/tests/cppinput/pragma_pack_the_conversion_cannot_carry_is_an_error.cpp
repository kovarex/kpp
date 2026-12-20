#include <cstdint>
#pragma pack(pop)
struct BeforePop { char c; int32_t i; };
#include <pshpack2.h>
#pragma pack(push, 3)
#pragma pack(push, 2)
#include <cstddef>
struct Packed { char c; int32_t i; };

int main()
{
  return sizeof(Packed) == 6 ? 0 : 1;
}
