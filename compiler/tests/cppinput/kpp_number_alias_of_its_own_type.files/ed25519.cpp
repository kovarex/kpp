#include "crypto.h"

namespace crypto
{
typedef uint8_t u8;
typedef uint64_t u64;
typedef float f32;

u64 wide(u8 x)
{
	return u64(x) * 2;
}

struct Words
{
	uint32_t u32;
	uint8_t u8;
};

double scale(double x)
{
	f32 half = 0.5f;
	size_t i16 = 0;
	for (int i = 1; i < 5; i++)
		i16 += 16;
	Words words = {64, 1};
	return words.u32 == i16 && words.u8 == 1 ? x * half : 0;
}
}
