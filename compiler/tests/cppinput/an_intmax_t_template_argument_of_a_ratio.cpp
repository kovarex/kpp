// cppinput: std::intmax_t is written i64 and uintmax_t u64, as int64_t and uint64_t are: a template argument deduced from an
// std::ratio, whose numbers kpp's are i64 (abseil's `template <std::intmax_t N> FromInt64(int64_t v, std::ratio<1, N>)`),
// where <cstdint>'s own is C's long on Linux and no call matched.
#include <cstdint>
#include <cstdio>
#include <ratio>

template<std::intmax_t N> constexpr int64_t scaled(int64_t value, std::ratio<1, N>) { return value * N; }
template<intmax_t Num, intmax_t Den> constexpr intmax_t parts(std::ratio<Num, Den>) { return Num * 100 + Den; }
static uintmax_t larger(uintmax_t a, uintmax_t b) { return a < b ? b : a; }

int main()
{
  constexpr int64_t thousand = scaled(5, std::milli{});
  printf("%d %d %d %d\n", int(thousand), int(scaled(2, std::ratio<1, 60>{})), int(parts(std::ratio<3, 9>{})), int(larger(4, 9)));
  return 0;
}
