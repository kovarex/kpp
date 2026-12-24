// A forward declaration the conversion removes takes the lines above it that are its own: a template's header and a
// line of its specifiers alone, a macro of `constexpr` (fast_float.h's FASTFLOAT_CONSTEXPR20 between a function
// template's header and its return type), and an explicit specialization's header with a macro of nothing after it
// (glog's logging.h `template <> GOOGLE_GLOG_DLL_DECL` above the declaration). Until 2026-12-14 they stayed, and the
// next declaration took them: the namespace after glog's, the next template after fast_float's.
#include <cstdint>
#include <type_traits>

#define NUMBERS_CONSTEXPR constexpr
#define NUMBERS_EXPORT

namespace numbers {
template <typename T> struct is_float : std::false_type {};
template <> struct is_float<double> : std::true_type {};

template <typename T>
NUMBERS_CONSTEXPR
    typename std::enable_if<is_float<T>::value, T>::type
    scaled(uint64_t mantissa, int factor) noexcept;

template <typename T>
inline int describe(const T& value) { return int(value); }

// Overrides for char types.
template <> NUMBERS_EXPORT
int describe(const char& value);
template <> NUMBERS_EXPORT
int describe(const unsigned char& value);

namespace detail {
inline int twice(int x) { return 2 * x; }
} // namespace detail

template <typename T>
NUMBERS_CONSTEXPR
    typename std::enable_if<is_float<T>::value, T>::type
    scaled(uint64_t mantissa, int factor) noexcept {
  return T(mantissa) * factor;
}

template <> int describe(const char& value) { return 100 + int(value); }
template <> int describe(const unsigned char& value) { return 200 + int(value); }
} // namespace numbers

int main() {
  if (numbers::scaled<double>(3, 2) != 6.0)
    return 1;
  if (numbers::describe('a') != 197)
    return 2;
  if (numbers::describe((unsigned char)1) != 201)
    return 3;
  return numbers::describe(5) == 5 && numbers::detail::twice(4) == 8 ? 0 : 4;
}
