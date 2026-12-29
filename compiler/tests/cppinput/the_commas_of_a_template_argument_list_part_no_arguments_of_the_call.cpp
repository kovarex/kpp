// cppinput: a call's arguments are parted by its own commas alone, by none of a template argument list, `digits<4, 2>()`, nor of a lambda's template parameters: a 64-bit conversion's cast stands around its own argument, a printf with such an argument is a print of pieces, std::to_string of a double written so has its six decimals, and std::get, std::visit and std::bind take the whole argument. Until 2026-12-29 the list's commas parted arguments: `digits<4, i64(2>())`, and "0.5" for the 0.500000 of `std::to_string(mean<int, long long>(5, -4))`
#include <cstddef>
#include <cstdio>
#include <functional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

extern "C" int snprintf(char* buffer, size_t size, const char* format, ...);

template<typename... Ts>
std::string text(const char* format, Ts... values)
{
  char out[200];
  snprintf(out, sizeof(out), format, values...);
  return out;
}

template<int A, int B, int C>
int digits() { return A * 100 + B * 10 + C; }
template<typename A, typename B>
auto sum(A a, B b) { return a + b; }
template<typename A, typename B>
double mean(A a, B b) { return double(a + b) / 2; }
template<bool Less, int N>
struct Flag { static constexpr int value = Less ? N : -N; };
template<typename A, typename B>
struct Both
{
  static size_t size() { return sizeof(A) + sizeof(B); }
  static int parts() { return 2; }
};

using Value = std::variant<int, std::string>;
template<typename A, typename B>
Value made(A a, B b) { return Value(int(a + b)); }
template<typename A, typename B>
const Value& same(const Value& v) { return v; }
int joined(int a, int b, int c) { return a * 100 + b * 10 + c; }
template<typename F, typename... Args>
auto later(F f, Args... args) { return std::bind(f, sum<int, Args>(1, args)...); }

int main()
{
  long long a = 3, b = -4;
  int n = 5, m = 9;
  std::vector<std::pair<int, std::pair<int, int>>> cells(3);
  int failures = text("%d %lld %lld", digits<4, 0, 2>(), a, n) != "402 3 5";
  failures += text("%zu %d %lld", Both<int, long long>::size(), Both<int, char>::parts(), m) != "12 2 9";
  failures += text("%lld %lld", Both<int, char>::parts(), sum<int, long long>(n, b)) != "2 1";
  failures += text("%d %zu %d", std::pair<int, int>(3, 4).second, cells.size(), n) != "4 3 5";
  failures += text("%d %zu", n, std::vector<std::pair<int, std::pair<int, int>>>(2).size()) != "5 2";
  failures += text("%d %lld", Flag<(3 > 2), 6>::value, n) != "6 5";
  failures += text("%d %d %lld", n < m, m > n, n) != "1 1 5";
  failures += text("%d %lld", []<int A, int B>(std::pair<int, int> p) { return A * p.first + B * p.second; }.template operator()<10, 1>({7, 8}), n) != "78 5";
  failures += std::to_string(mean<int, long long>(n, b)) != "0.500000";
  Value name = std::string("name");
  failures += std::get<int>(made<int, long>(3, 4)) != 7;
  failures += std::get<std::string>(same<int, char>(name)) != "name" || std::holds_alternative<int>(same<int, char>(name));
  failures += std::visit([](const auto& value) { return sizeof(value) == sizeof(int); }, same<int, char>(name));
  failures += later(joined, 1, 2, 3)() != 234;
  printf("%d %lld %d\n", digits<4, 0, 2>(), a, std::pair<int, int>(3, 4).second);
  printf("%05d|%zu\n", digits<1, 2, 3>(), Both<int, long long>::size());
  return failures;
}
