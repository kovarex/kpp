// cppinput: a function that a macro's use at a namespace's scope declares, the global one's or a named one's, is the
// program's like one written out: a bare call of its name calls it, not the library's function of the name. GMP's gmpxx.h,
// `__GMP_DEFINE_UNARY_FUNCTION(abs, __gmp_abs_function)`: until 2026-12-29 its callers' `abs(x)` was written `std::abs(x)`,
// "no abs takes".
struct Exact
{
	int value;
};

#define DEFINE_UNARY(function, text)     \
	Exact function(const Exact &e)         \
	{                                      \
		return Exact{text};                  \
	}

DEFINE_UNARY(abs, e.value < 0 ? -e.value : e.value)
DEFINE_UNARY(floor, e.value - e.value % 10)

namespace whole
{
	struct Number
	{
		int value;
	};

#define DEFINE_ROUNDING(function, sum) \
	template <class T>                   \
	int function(const T &n)             \
	{                                    \
		return (n.value + sum) / 10 * 10;  \
	}

	DEFINE_ROUNDING(round, 5)
	DEFINE_ROUNDING(ceil, 9)

	int both(const Number &n)
	{
		return round(n) + ceil(n);
	}
}

int main()
{
	if (abs(Exact{-3}).value != 3 || floor(Exact{27}).value != 20)
		return 1;
	const whole::Number n{42};
	return whole::both(n) + round(n) - 130;
}
