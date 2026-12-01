// cppinput: clang's, GCC's and MSVC's `__builtin_bit_cast(To, from)`, which takes the type as its first argument,
// converts to the library's std::bitCast<To>(from) (Unreal's BitCast), where the builtin was undeclared
#include <cstdint>

template <typename ToType, typename FromType>
inline ToType BitCast(const FromType& From)
{
  return __builtin_bit_cast(ToType, From);
}

int main()
{
  uint32_t One = BitCast<uint32_t>(1.0f);
  float Back = __builtin_bit_cast(float, One + 0x00800000u);
  return One == 0x3f800000u && Back == 2.0f ? 0 : 1;
}
