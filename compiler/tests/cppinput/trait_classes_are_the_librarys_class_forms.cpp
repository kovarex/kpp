// cppinput: a trait's class (<type_traits>'s is_integral, is_pointer, is_base_of, ...) is the library's class form
// of it (IsIntegral), a class of its own derived from BoolConstant: a partial
// specialization deduces T from it, a call given one picks a template over the true_type overload, a tag picks
// true_type's or false_type's, and it is a base, a conjunction's argument and a bool. `::value` is the trait's value.
// As abseil's traits and tag dispatch use them (hash.h's conjunction of is_integral and others).
#include <type_traits>

template <typename T>
struct Kind {
	static constexpr int value = 0;
};
template <typename T>
struct Kind<std::is_integral<T>> {
	static constexpr int value = 1;
};

template <typename U>
int Pick(U) { return 1; }
int Pick(std::true_type) { return 2; }
int Tag(std::true_type) { return 4; }
int Tag(std::false_type) { return 5; }

template <typename T>
struct Small : std::is_integral<T> {};

template <typename T>
int Flag()
{
	if (std::is_floating_point<T>()) return 6;
	return std::conjunction<std::is_integral<T>, std::is_signed<T>>::value ? 7 : 8;
}

int main()
{
	int failures = 0;
	if (Kind<std::is_integral<long>>::value != 1) ++failures;
	if (Pick(std::is_integral<int>()) != 1) ++failures;
	if (Tag(std::is_integral<int>()) != 4) ++failures;
	if (Tag(std::is_pointer<int>{}) != 5) ++failures;
	if (!Small<char>::value) ++failures;
	if (Flag<double>() != 6 || Flag<int>() != 7 || Flag<unsigned>() != 8) ++failures;
	if (!std::is_base_of<std::true_type, std::is_void<void>>::value) ++failures;
	return failures;
}
