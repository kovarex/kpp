// Classes under #pragma pack in its forms (push and pop, a label, pack(N) and pack() without push, in a function,
// nested, derived, with a vtable pointer, a template and its specialization): each written [[packed(N)]] (Unreal's
// ADPCMAudioInfo.h's WAV headers under pack(2), FileHelper.cpp's BITMAPFILEHEADER under pack(1) in a function), so
// that each size, alignment and offset is C++'s.
#include <cstdio>
#include <cstdint>
#include <cstddef>

#pragma pack(push, 2)
struct WaveFormatHeader
{
  uint16_t wFormatTag;
  uint16_t nChannels;
  uint32_t nSamplesPerSec;
  uint32_t nAvgBytesPerSec;
  uint16_t nBlockAlign;
  uint16_t wBitsPerSample;
  uint16_t cbSize;
};
#pragma pack(pop)

#pragma pack(push, 2)
struct AdpcmFormatHeader
{
  WaveFormatHeader BaseFormat;
  uint16_t wSamplesPerBlock;
  uint16_t wNumCoef;
  int16_t aCoef[2][7];
  uint32_t samplesPerChannel;
  uint8_t tail;
};
#pragma pack(pop)

#pragma pack(push, 4)
struct VertexInputStream
{
  uint32_t StreamIndex : 4;
  uint32_t Offset : 28;
  union
  {
    void* Buffer;
    uint64_t Raw;
  };
};
struct CachedInfo
{
  uint32_t a;
  uint64_t SortKey;
  int32_t b;
};
#pragma pack(pop)

#pragma pack(4)
struct NoPush { char c; double d; };
#pragma pack()
struct AfterReset { char c; double d; };

#pragma pack(push, outer, 2)
struct Labelled { char c; int32_t i; };
#pragma pack(push, 1)
struct Inner1 { char c; int32_t i; };
#pragma pack(pop, outer)
struct AfterLabel { char c; int32_t i; };

#pragma pack(push, 2)
struct Base2 { char c; int32_t i; };
struct Derived2 : Base2 { char d; int64_t e; };
struct Outer2
{
  char c;
  struct Nested { char x; int64_t y; } n;
  int64_t z;
};
template<typename T> struct Holder2 { char c; T t; };
union Union2 { char c[3]; int32_t i; };
#pragma pack(pop)

#pragma pack(push, 4)
struct Virtual4 { virtual ~Virtual4() {} char c; int64_t e; };
#pragma pack(pop)

#pragma pack(push, 1)
struct P1Base { char c; int32_t i; };
struct P1Derived : P1Base { char d; int64_t e; };
struct P1Virtual { virtual ~P1Virtual() {} char c; int64_t e; };
#pragma pack(pop)

#pragma pack(push, 16)
struct P16Plain { char c; int64_t e; };
#pragma pack(pop)

#pragma pack(push, 2)
template<> struct Holder2<char> { char c; int64_t t; };
struct Array2 { char c; int64_t e[3]; };
#pragma pack(pop)
struct Outside { char c; Holder2<int64_t> h; };

#pragma pack(push, 8)
struct Pack8 { char c; int64_t e; };
#pragma pack(pop)

#define S(T) (long)sizeof(T), (long)alignof(T)
#define O(T, m) (long)offsetof(T, m)

int main()
{
#pragma pack(push, 2)
  struct Local2 { char c; int32_t i; };
#pragma pack(pop)
#pragma pack(push, 1)
  struct Local1 { uint16_t bfType; uint32_t bfSize; uint16_t r1; uint16_t r2; uint32_t bfOffBits; };
#pragma pack(pop)
  long values[] = {
    S(WaveFormatHeader), O(WaveFormatHeader, nSamplesPerSec), O(WaveFormatHeader, cbSize),
    S(AdpcmFormatHeader), O(AdpcmFormatHeader, wSamplesPerBlock), O(AdpcmFormatHeader, aCoef), O(AdpcmFormatHeader, samplesPerChannel), O(AdpcmFormatHeader, tail),
    S(VertexInputStream), O(VertexInputStream, Buffer),
    S(CachedInfo), O(CachedInfo, SortKey), O(CachedInfo, b),
    S(NoPush), O(NoPush, d), S(AfterReset), O(AfterReset, d),
    S(Labelled), O(Labelled, i), S(Inner1), O(Inner1, i), S(AfterLabel), O(AfterLabel, i),
    S(Base2), S(Derived2), O(Derived2, d), O(Derived2, e),
    S(Outer2), O(Outer2, n), O(Outer2, z), S(Outer2::Nested), O(Outer2::Nested, y),
    S(Holder2<int32_t>), O(Holder2<int32_t>, t), S(Holder2<double>), O(Holder2<double>, t),
    S(Union2),
    S(Virtual4), O(Virtual4, c), O(Virtual4, e),
    S(Pack8), O(Pack8, e),
    S(P1Base), O(P1Base, i), S(P1Derived), O(P1Derived, d), O(P1Derived, e), S(P1Virtual), O(P1Virtual, c), O(P1Virtual, e),
    S(P16Plain), O(P16Plain, e), S(Holder2<char>), O(Holder2<char>, t), S(Array2), O(Array2, e), S(Outside), O(Outside, h),
    S(Local2), O(Local2, i), S(Local1), O(Local1, bfSize), O(Local1, bfOffBits),
  };
  // (clang's, on x86-64 Linux and Windows alike)
  long expected[] = {18, 2, 4, 16, 56, 2, 18, 22, 50, 54, 12, 4, 4, 16, 4, 4, 12, 12, 4, 4, 16, 8, 8, 6, 2, 2, 5, 1, 1, 8, 4, 4, 6, 2, 16, 2, 6, 8, 20, 2, 2, 12, 10, 2, 2, 6, 2, 2, 10, 2, 2, 4, 2, 20, 4, 8, 12, 16, 8, 8, 5, 1, 1, 14, 1, 5, 6, 17, 1, 8, 9, 16, 8, 8, 10, 2, 2, 26, 2, 2, 12, 2, 2, 6, 2, 2, 14, 1, 2, 10};
  int wrong = 0;
  for (int i = 0; i < (int)(sizeof(values) / sizeof(values[0])); ++i)
    if (values[i] != expected[i])
    {
      printf("value %d: %ld, C++'s %ld\n", i, values[i], expected[i]);
      ++wrong;
    }
  return wrong;
}
