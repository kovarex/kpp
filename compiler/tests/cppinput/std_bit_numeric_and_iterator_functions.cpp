// The standard library's <bit>, <numeric> and <iterator> functions that kpp's library has, by its names: bit_cast is
// bitCast, countl_zero countlZero and so on, and byteswap, rotl, popcount, iota, reduce, cbegin and cend keep theirs.
// Unmapped, a name lost its `std::`: OpenTTD's 19 errors "'byteswap' is not declared; did you mean std::byteswap?",
// 14 "'bit_cast' is not declared", iota 2, reduce, cbegin and rotl one each.
#include <bit>
#include <cstdint>
#include <iterator>
#include <numeric>

int main()
{
	float one = 1.0f;
	uint32_t bits = std::bit_cast<uint32_t>(one);
	uint32_t swapped = std::byteswap(uint32_t(0x11223344));
	uint32_t rotated = std::rotl(uint32_t(0x80000001), 1);
	int counted = std::popcount(uint8_t(0xF0)) + std::countl_zero(uint16_t(1)) + std::countr_zero(uint8_t(8)) +
	              std::countl_one(uint8_t(0xC0)) + std::countr_one(uint8_t(7)) + std::bit_width(uint32_t(5));
	bool single = std::has_single_bit(64u) && !std::has_single_bit(65u);
	uint32_t rounded = std::bit_ceil(5u) + std::bit_floor(5u);
	int values[5];
	std::iota(std::begin(values), std::end(values), 1);
	int sum = std::reduce(std::cbegin(values), std::cend(values));
	return bits == 0x3F800000u && swapped == 0x44332211u && rotated == 3u && counted == 4 + 15 + 3 + 2 + 3 + 3 && single &&
	               rounded == 8u + 4u && sum == 15
	           ? 0
	           : 1;
}
