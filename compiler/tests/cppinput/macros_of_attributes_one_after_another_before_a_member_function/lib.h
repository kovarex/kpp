#pragma once

/* A library's attribute macros, as json.hpp's hedley macros: GCC's attributes where the build has GCC's, others or
 * nothing elsewhere; two of them, or one and a function-like one, before a member function. */
#if defined(__GNUC__)
#define LIB_RETURNS_NON_NULL __attribute__((__returns_nonnull__))
#define LIB_CONST __attribute__((__const__))
#define LIB_WARN_UNUSED_RESULT __attribute__((__warn_unused_result__))
#define LIB_DEPRECATED_FOR(since, replacement) __attribute__((__deprecated__("Since " #since "; use " #replacement)))
#elif defined(_MSC_VER)
#define LIB_RETURNS_NON_NULL _Ret_notnull_
#define LIB_CONST
#define LIB_WARN_UNUSED_RESULT _Check_return_
#define LIB_DEPRECATED_FOR(since, replacement) __declspec(deprecated("Since " #since "; use " #replacement))
#else
#define LIB_RETURNS_NON_NULL
#define LIB_CONST
#define LIB_WARN_UNUSED_RESULT
#define LIB_DEPRECATED_FOR(since, replacement)
#endif

namespace lib
{

class Token
{
  public:
    LIB_RETURNS_NON_NULL
    LIB_CONST
    static const char* name(int kind)
    {
        return kind == 0 ? "number" : "other";
    }

    LIB_WARN_UNUSED_RESULT
    LIB_DEPRECATED_FOR(1.1, name(kind))
    static int length(int kind)
    {
        return kind == 0 ? 6 : 5;
    }
};

}  // namespace lib
