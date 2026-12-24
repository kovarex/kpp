// cppinput: a name of the library qualified with a namespace whose header's `using std::NAME;` makes it the
// library's, in a macro's text written out at its uses, is the library's name there as in code: Imath's
// IMATH_ENABLE_IF, `IMATH_INTERNAL_NAMESPACE::enable_if_t<(__VA_ARGS__), int> = 0`, was written
// `Imath_3_2::enable_if_t` at each of its 50 uses until 2026-12-19, which the namespace does not declare.
#include "traits.h"

template <class S> int narrowed(S value)
{
  return LIB_ONLY_IF(Lib_1_0::is_small<S>::value, value);
}

LIB_INT two = 2;

int main()
{
  return narrowed(1) + two == 3 ? 0 : 1;
}
