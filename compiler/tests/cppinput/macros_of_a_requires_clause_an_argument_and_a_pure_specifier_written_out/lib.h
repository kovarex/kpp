#pragma once

/* A library's macros of what follows a template's head or a function's parameters, as oneTBB's: a requires clause where
 * the compiler has concepts, nothing where it has none; one argument more where a preview is on, nothing where it is
 * off; a pure virtual function's specifier, or a body that reports the call where the build has a handler. */
#if __cpp_concepts >= 201907L
#define LIB_CONCEPTS_PRESENT 1
#define LIB_requires(...) requires __VA_ARGS__
#else
#define LIB_CONCEPTS_PRESENT 0
#define LIB_requires(...)
#endif

#if LIB_PREVIEW_TRACE
#define LIB_TRACE_ARG(trace) , trace
#else
#define LIB_TRACE_ARG(trace)
#endif

#ifdef LIB_PURE_VIRTUAL_HANDLER
#define LIB_PURE(T) {LIB_PURE_VIRTUAL_HANDLER(); return (T)0;}
#else
#define LIB_PURE(T) = 0;
#endif

namespace lib
{

#if LIB_CONCEPTS_PRESENT
template <typename T>
concept summable = requires(T a, T b) { a + b; };
#endif

template <typename T>
    LIB_requires(summable<T> &&
                 (sizeof(T) <= 8))
T sum(const T& a, const T& b LIB_TRACE_ARG(int trace))
{
    return a + b;
}

class Source
{
  public:
    virtual ~Source() {}

    //! The next value.
    virtual int next() LIB_PURE(int)
};

}  // namespace lib
