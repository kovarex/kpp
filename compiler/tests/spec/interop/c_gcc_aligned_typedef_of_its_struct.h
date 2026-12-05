/* For interop/c_gcc_aligned_typedef_of_its_struct.kpp: a typedef to which GCC's aligned attribute gives an alignment of
   its own, of the struct its declaration defines (MinGW-w64's setjmp.h, under its #pragma pack(8): `typedef
   __attribute__((aligned(16))) struct _SETJMP_FLOAT128 { unsigned long long Part[2]; } SETJMP_FLOAT128;`, an array of
   which is jmp_buf, and of which its _JUMP_BUFFER's Xmm6 to Xmm15 are): the attribute before the keyword or after the
   typedef's name, of a struct with a tag or without one; the typedef as a member under the pack and without it, and in
   an array. */
#pragma pack(push, 8)
typedef __attribute__((aligned(16))) struct SpecFloat128 { unsigned long long part[2]; } SpecAlignedFloat128;
typedef struct SpecPair { long long first; long long second; } SpecAlignedPair __attribute__((aligned(16)));
typedef __attribute__((aligned(16))) struct { unsigned int words[4]; } SpecAlignedWords;
typedef SpecAlignedFloat128 SpecElement;
typedef struct SpecJumpBuffer
{
  unsigned long long frame;
  unsigned int csr;
  unsigned short control;
  unsigned short spare;
  SpecAlignedFloat128 xmm6;
  SpecAlignedFloat128 xmm7;
} SpecJumpBuffer;
typedef SpecElement spec_jmp_buf[4];
#pragma pack(pop)
struct SpecHoldsAligned { char kind; SpecAlignedFloat128 value; };

unsigned long long spec_layout(int which);
void spec_fill(SpecAlignedFloat128* value, spec_jmp_buf buffer, SpecAlignedWords* words, SpecJumpBuffer* jump);
unsigned long long spec_sum(const struct SpecFloat128* value);
