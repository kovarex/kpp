#pragma once
#define LIB_MAJOR 3
#define LIB_CONCAT_1(x, y) x##y
#define LIB_CONCAT(x, y) LIB_CONCAT_1(x, y)
#if LIB_MAJOR > 2
	#define LIB_NAMESPACE_START namespace lib { inline namespace LIB_CONCAT(v, LIB_MAJOR)
	#define LIB_NAMESPACE_END } static_assert(true)
#else
	#define LIB_NAMESPACE_START namespace lib
	#define LIB_NAMESPACE_END static_assert(true)
#endif
#define LIB_IMPL_NAMESPACE_START LIB_NAMESPACE_START { namespace impl
#define LIB_IMPL_NAMESPACE_END } LIB_NAMESPACE_END

LIB_IMPL_NAMESPACE_START
{
	inline int hidden(int value) { return value * 2; }
}
LIB_IMPL_NAMESPACE_END;

LIB_NAMESPACE_START
{
	inline int shown(int value) { return impl::hidden(value) + 1; }
}
LIB_NAMESPACE_END;
