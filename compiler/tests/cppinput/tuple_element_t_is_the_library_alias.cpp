// cppinput: C++'s tuple_element_t<I, T>, and tuple_element<I, T>'s type, are the library's TupleElementType<I, T>, the
// type of element I of a tuple-like type, a const one's const. As OpenTTD's command_func.h, which compares the first
// element's type of a command's arguments with TileIndex, and its network_command.cpp, which takes a callback's type
// from a constexpr tuple of them.
#include <tuple>
#include <type_traits>

static constexpr auto callbacks = std::make_tuple(1, 2.5, 'c');

template <typename P>
int First(const P &p)
{
	using A = typename std::tuple_element<0, P>::type;
	static_assert(std::is_same_v<std::tuple_element_t<1, P>, double>);
	return int(sizeof(A)) + std::get<0>(p) + int(std::tuple_size_v<P>);
}

int main()
{
	std::tuple<int, double> t(3, 1.5);
	static_assert(std::is_same_v<std::tuple_element_t<2, decltype(callbacks)>, const char>);
	static_assert(std::tuple_size_v<decltype(callbacks)> == 3);
	return First(t) == 9 ? 0 : 1;
}
