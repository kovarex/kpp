/* GCC's aligned attribute after an array's bounds, as stb_image writes its STBI_SIMD_ALIGN for GCC and clang
   (`short data[64] __attribute__((aligned(16)));`, SDL3's SDL_stb.c on Linux): the declarator's alone, a local's, a
   global's and a member's, and kept as written. The converter's parse said "expected ';' after declaration" (only an
   imported header took an attribute there), and so did kpp's. */
#include <stddef.h>
#include <stdint.h>

struct Block
{
  unsigned char tag;
  unsigned char bytes[3] __attribute__((aligned(8))), after[1];
};

static unsigned short table[4] __attribute__((aligned(64))) = {1, 2, 3, 4};

static int sum(const short* values, int count)
{
  int total = 0;
  for (int i = 0; i < count; ++i)
    total += values[i];
  return total;
}

int main(void)
{
  short data[64] __attribute__((aligned(256)));
  for (int i = 0; i < 64; ++i)
    data[i] = (short)i;
  if ((uintptr_t)data % 256 != 0 || (uintptr_t)table % 64 != 0)
    return 1;
  if (sizeof(struct Block) != 16 || offsetof(struct Block, bytes) != 8 || offsetof(struct Block, after) != 11)
    return 2;
  return sum(data, 64) == 2016 && table[3] == 4 ? 0 : 3;
}
