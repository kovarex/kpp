// MSVC's sized integer types, alone or after signed or unsigned, are kpp's integer names as C's other
// type words are: imgui.h's `typedef unsigned __int64 ImU64;`, its MSVC branch, was written
// `typedef u32 __int64 ImU64;` (unsigned taken for the whole type).
typedef unsigned __int64 U64;
typedef __int64 I64;
typedef unsigned __int32 U32;
typedef signed __int16 I16;
typedef unsigned __int8 U8;

__int64 doubled(unsigned __int32 x)
{
  return (__int64)x * 2;
}

int main()
{
  if (sizeof(U64) != 8 || sizeof(I64) != 8 || sizeof(U32) != 4 || sizeof(I16) != 2 || sizeof(U8) != 1)
    return 1;
  U64 all = ~(U64)0;
  I64 negative = -1;
  if (all != 18446744073709551615ull || negative >= 0)
    return 2;
  if (doubled(4000000000u) != 8000000000ll)
    return 3;
  return 0;
}
