// cppinput: a local whose specifiers follow its type, `TDesc<N, Args...> static const Desc(...);`, is a static local, as
// `static const TDesc<N, Args...> Desc(...);` is (Unreal's RHIBreadcrumbs.h, RHI_BREADCRUMB_PRIVATE_DEFINE's
// `TRHIBreadcrumbDesc<...> static const Desc(FRHIBreadcrumbData(...), FormatString, Values...);`, in every breadcrumb).
// Until 2026-12-20 the conversion's parse took the statement for an expression when a template's arguments ended the
// type, and lost at `static`, "expected ';' after expression"; so did kpp's.
#include <cstdio>

template <int N, typename... T> struct Desc
{
	const char* name;
	int made;
	Desc(const char* n, int m) : name(n), made(m) {}
};

template <typename T> struct Traits
{
	using DescType = T;
};

int built = 0;

template <typename... V> const Desc<2, V...>* describe(V... values)
{
	Desc<2, typename Traits<V>::DescType...> static const d("breadcrumb", ++built + int(sizeof...(values)));
	return &d;
}

int main()
{
	auto first = [&](auto&&... values) { return describe(values...); };
	const Desc<2, int, double>* a = first(1, 2.0);
	const Desc<2, int, double>* b = first(3, 4.0);
	printf("%s %d %d %d\n", a->name, a->made, built, a == b);
	return a == b && a->made == 3 && built == 1 ? 0 : 1;
}
