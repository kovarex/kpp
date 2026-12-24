// cppinput: the program's own namespace std holding a specialization of numeric_limits for its own type (Imath's
// half.h: `namespace std { template <> class numeric_limits<half> {...}; }`): a specialization of the library's
// Limits, written outside the block (kpp's std is the library's, which a program does not add to), and the names its
// body finds in std bare, float_round_style and round_to_nearest, float_denorm_style and denorm_present, the
// library's FloatRoundStyle and FloatDenormStyle; a template reads the program's values through it.
#include <cstdint>
#include <limits>

namespace geometry
{
struct Half
{
	uint16_t bits;
	constexpr Half(uint16_t value) : bits(value) {}
};
}

namespace std
{

template <> class numeric_limits<geometry::Half>
{
public:
	static const bool is_specialized = true;
	static constexpr geometry::Half max() noexcept { return geometry::Half(0x7bff); }
	static constexpr int digits = 11;
	static constexpr bool is_signed = true;
	static constexpr float_denorm_style has_denorm = denorm_present;
	static constexpr bool traps = true;
	static constexpr float_round_style round_style = round_to_nearest;
};

} // namespace std

template <class T>
static int digitsOf()
{
	return std::numeric_limits<T>::digits;
}

int main()
{
	int failures = 0;
	if (!std::numeric_limits<geometry::Half>::is_specialized || std::numeric_limits<geometry::Half>::max().bits != 0x7bff) ++failures;
	if (digitsOf<geometry::Half>() != 11 || digitsOf<float>() != 24) ++failures;
	if (std::numeric_limits<geometry::Half>::round_style != std::round_to_nearest) ++failures;
	if (std::numeric_limits<geometry::Half>::has_denorm != std::denorm_present || !std::numeric_limits<geometry::Half>::traps) ++failures;
	if (std::numeric_limits<double>::round_style != std::round_to_nearest || std::numeric_limits<int>::round_style != std::round_toward_zero) ++failures;
	if (std::numeric_limits<float>::has_denorm != std::denorm_present || std::numeric_limits<unsigned>::has_denorm != std::denorm_absent) ++failures;
	if (std::numeric_limits<double>::has_denorm_loss) ++failures;
	return failures;
}
