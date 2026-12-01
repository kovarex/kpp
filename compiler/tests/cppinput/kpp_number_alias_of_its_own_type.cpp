// cppinput: an alias of one of kpp's number names for that same type (Monocypher's `typedef uint8_t u8;` and `typedef
// int32_t i32;` in its namespace, in two files) goes: kpp's number names are built in and nothing may declare one
// (design.md 13), and its uses are kpp's type, which it named. Not renamed after its file as two .cpp files' aliases
// of one name otherwise are (ed25519.cpp's u8 and u64). A local of such a name (ed25519.cpp's `size_t i16`) is
// renamed (i16_); a data member keeps its name (Words' u32 and u8), which a bare name never finds in kpp.
#include "crypto.h"

namespace crypto
{
typedef int8_t   i8;
typedef uint8_t  u8;
typedef int16_t  i16;
typedef uint32_t u32;
typedef int32_t  i32;
typedef int64_t  i64;
typedef unsigned long long u64;
using usize = std::size_t;
typedef double f64;

u8 low(u32 x)
{
	return u8(x & 0xff);
}

i64 add(i32 a, i8 b)
{
	i16 small = b;
	usize bytes = sizeof(u64);
	return i64(a) + small + i64(bytes) - 8;
}
}

int main()
{
	double half = crypto::scale(1.0);
	return crypto::low(0x1234) == 0x34 && crypto::add(40, 2) == 42 && crypto::wide(3) == 6 && half == 0.5 ? 0 : 1;
}
