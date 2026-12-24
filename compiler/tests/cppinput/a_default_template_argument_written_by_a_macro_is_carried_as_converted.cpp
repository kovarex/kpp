// cppinput: a default template argument that a macro call writes (fast_float's `#define FASTFLOAT_ENABLE_IF(...) typename
// std::enable_if<(__VA_ARGS__), int>::type`, in `template <typename T, typename UC = char, typename =
// FASTFLOAT_ENABLE_IF(is_supported_float_type<T>::value)>` on the declarations of its two from_chars overloads, defined
// further on with `template <typename T, typename UC, typename>`), on a declaration that goes, is carried to the
// definition as the declaration's conversion writes it: the macro written out and its library names converted. Until
// 2026-12-20 the declaration's text was carried as written, "'LIB_ENABLE_IF' is not declared", and each call was ambiguous
// between the two overloads (Blender's csv_reader, ply_import and node_fn_string_to_value).
#include <type_traits>

#define LIB_ENABLE_IF(...)                                                     \
  typename std::enable_if<(__VA_ARGS__), int>::type

enum class Format
{
	General,
	Fixed
};

template <typename T, typename = LIB_ENABLE_IF(std::is_floating_point<T>::value)>
int parse(const char* text, T& value, Format format = Format::General);

template <typename T, typename = LIB_ENABLE_IF(std::is_integral<T>::value)>
int parse(const char* text, T& value, int base = 10);

template <typename T, typename = LIB_ENABLE_IF(std::is_integral<T>::value)>
struct Counter;

template <typename T, typename>
int parse(const char* text, T& value, Format format)
{
	value = T(text[0] - '0') + T(0.5);
	return format == Format::General ? 1 : 2;
}

template <typename T, typename>
int parse(const char* text, T& value, int base)
{
	value = T(text[0] - '0');
	return base == 10 ? 3 : 4;
}

template <typename T, typename>
struct Counter
{
	T count = 0;
};

int main()
{
	float f = 0;
	int i = 0;
	if (parse("1", f) != 1 || f != 1.5f)
		return 1;
	if (parse("2", i) != 3 || i != 2)
		return 2;
	if (parse("3", f, Format::Fixed) != 2 || parse("4", i, 16) != 4)
		return 3;
	Counter<int> counter;
	counter.count += 5;
	return counter.count == 5 ? 0 : 4;
}
