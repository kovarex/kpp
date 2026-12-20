// cppinput: the uses of a std name the converter has no kpp name for, after its using-declaration (which goes, with its
// TODO), are written as `std::NAME` is: `::NAME` where a closer declaration of the name would be found instead, so that
// Eigen's `using std::ldexp; return ldexp(x, e);` in its namespace numext, beside numext's own template ldexp, calls C's
// ldexp, as C++'s does, not itself; bare elsewhere, as fma is in Eigen's has_fma, found where nothing closer declares it.
#include <cmath>
#include <type_traits>
#include <utility>

namespace numext {
template <typename Scalar>
Scalar ldexp(const Scalar& x, int e)
{
	using std::ldexp;
	return ldexp(x, e);
}
}

namespace detail {
template <typename T, typename EnableIf = void>
struct has_fma : public std::false_type {};

using std::fma;

template <typename T>
struct has_fma<
	T, std::enable_if_t<std::is_same<T, decltype(fma(std::declval<T>(), std::declval<T>(), std::declval<T>()))>::value>>
	: public std::true_type {};
}

int main()
{
	static_assert(detail::has_fma<float>::value && detail::has_fma<double>::value && !detail::has_fma<int>::value);
	return numext::ldexp(1.5, 3) == 12.0 ? 0 : 1;
}
