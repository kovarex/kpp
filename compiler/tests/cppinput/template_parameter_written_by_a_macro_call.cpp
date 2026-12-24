// cppinput: a template parameter a macro call writes (Imath's ImathTypeTraits.h, `#define IMATH_ENABLE_IF(...)
// std::enable_if_t<(__VA_ARGS__), int> = 0`, in `template <typename V, IMATH_ENABLE_IF(has_xy<V, T>::value)>`): the
// macro's text is written out in its place and the declaration after the header is converted, a constructor's
// `explicit` removed, a converting one's `implicit` added and a member named bare in its body through this. The parse
// of the C++ lost each such declaration until 2026-12-19 ("expected '>' after template parameters"), which kept them as
// written.
#include <type_traits>

#define LIB_ENABLE_IF(...) std::enable_if_t<(__VA_ARGS__), int> = 0

template <class V> struct has_xy
{
	template <class C> static auto test(int) -> decltype(C{}.x, C{}.y, std::true_type{});
	template <class C> static std::false_type test(...);
	static constexpr bool value = decltype(test<V>(0))::value;
};

struct Point
{
	float x = 0, y = 0;
};

template <class T>
class Vec2
{
public:
	T x, y;
	constexpr Vec2(T a, T b) : x(a), y(b) {}

	template <typename V, LIB_ENABLE_IF(has_xy<V>::value)>
	explicit constexpr Vec2(const V& v) : Vec2(T(v.x), T(v.y))
	{
	}

	template <typename S, LIB_ENABLE_IF(std::is_integral<S>::value)>
	constexpr Vec2(S both) : x(T(both)), y(T(both))
	{
	}

	template <typename V, LIB_ENABLE_IF(has_xy<V>::value)>
	const Vec2& operator=(const V& v)
	{
		x = T(v.x);
		y = T(v.y);
		return *this;
	}

	template <class T2 = T, LIB_ENABLE_IF(!std::is_integral<T2>::value)>
	T length2() const
	{
		return x * x + y * y;
	}
};

static float sum(Vec2<float> v)
{
	return v.x + v.y;
}

int main()
{
	Point p;
	p.x = 3;
	p.y = 4;
	Vec2<float> a(p);
	Vec2<float> b(1.0f, 1.0f);
	b = p;
	int failures = 0;
	if (a.length2() != 25 || b.length2() != 25) ++failures;
	if (sum(2) != 4) ++failures;
	return failures;
}
