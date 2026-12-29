// cppinput: the program's own namespace std whose specializations of the library's templates a macro declares, beside one
// written out: each is a specialization of the library's template outside the block, its type named Type, as those written
// out are. GMP's gmpxx.h, `__GMPXX_DECLARE_COMMON_TYPE(signed char);`, two specializations of std::common_type: until
// 2026-12-29 the block stayed, "'std' is the name of the library std, which qualifies its names".
#include <limits>
#include <type_traits>

template <class T>
struct Exact
{
	T value;
};

namespace std
{
	template <class T, class U>
	struct common_type<Exact<T>, Exact<U>>
	{
		typedef Exact<T> type;
	};

#define DECLARE_COMMON_TYPE(typ)        \
	template <class T>                    \
	struct common_type<Exact<T>, typ>     \
	{                                     \
		typedef Exact<T> type;              \
	};                                    \
                                        \
	template <class T>                    \
	struct common_type<typ, Exact<T>>     \
	{                                     \
		typedef Exact<T> type;              \
	}

	DECLARE_COMMON_TYPE(signed char);
	DECLARE_COMMON_TYPE(unsigned int);
#undef DECLARE_COMMON_TYPE

#define DECLARE_LIMITS(type_, digits_)       \
	template <> class numeric_limits<type_>    \
	{                                          \
	public:                                    \
		static const bool is_specialized = true; \
		static const int digits = digits_;       \
	};
	DECLARE_LIMITS(Exact<int>, 31)
	DECLARE_LIMITS(Exact<short>, 15)
}

int main()
{
	std::common_type_t<Exact<int>, signed char> first{-5};
	std::common_type_t<unsigned int, Exact<int>> second{7};
	std::common_type<Exact<int>, Exact<short>>::type third{9};
	if (first.value != -5 || second.value != 7 || third.value != 9)
		return 1;
	return std::numeric_limits<Exact<int>>::digits + std::numeric_limits<Exact<short>>::digits - 46;
}
