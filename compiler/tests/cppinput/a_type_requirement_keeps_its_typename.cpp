// cppinput: a requires-expression's type requirement keeps its `typename` whatever its name is made of: a trait's type
// (`typename std::remove_pointer_t<T>::Pool;`, OpenTTD's saveload.h), a member template's (`typename
// T::template Rebind<int>;`), a class template's member. Without it, which is how it was converted where a part of the
// name had template arguments, the requirement is of a name alone, which a value of that name meets too.

#include <type_traits>

struct Pooled { struct Pool { int n; }; };
struct Counted { static constexpr int Pool = 3; };
struct Plain { };
struct Rebinding { template <typename U> struct Rebind { U value; }; };
struct Calling { template <typename U> static int Rebind() { return 1; } };

template <typename T> struct Wrap { using Type = T; };
template <typename T> struct Traits { static constexpr int Type = 2; };

template <typename T> bool pooled() { return requires { typename std::remove_pointer_t<T>::Pool; }; }
template <typename T> bool member() { return requires { typename T::Pool; }; }
template <typename T> bool nested() { return requires { typename Wrap<T>::Type::Pool; }; }
template <typename T> bool second() { return requires(T t) { t; typename Wrap<typename Wrap<T>::Type>::Type::Pool; }; }
template <typename T> bool rebinds() { return requires { typename T::template Rebind<int>; }; }
template <template <typename> class Of> bool typed() { return requires { typename Of<int>::Type; }; }

// (a declaration's is not needed)
template <typename T> int declared()
{
	typename T::Pool pool{};
	return pool.n;
}

int main()
{
	int failed = 0;
	failed += pooled<Pooled *>() ? 0 : 1;
	failed += pooled<Counted *>() ? 1 : 0;
	failed += pooled<Plain *>() ? 1 : 0;
	failed += member<Pooled>() && !member<Counted>() && !member<Plain>() ? 0 : 1;
	failed += nested<Pooled>() && !nested<Counted>() && !nested<Plain>() ? 0 : 1;
	failed += second<Pooled>() && !second<Counted>() && !second<Plain>() ? 0 : 1;
	failed += rebinds<Rebinding>() && !rebinds<Calling>() && !rebinds<Plain>() ? 0 : 1;
	failed += typed<Wrap>() && !typed<Traits>() ? 0 : 1;
	failed += declared<Pooled>() == 0 ? 0 : 1;
	return failed;
}
