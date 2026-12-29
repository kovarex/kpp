// cppinput: an argument that a 64-bit conversion (%zu, %lld) of a text before it reads, in a call or a construction that need be no printf, keeps the type that C++ passes where the declarations tell it (64 bits, no integer, a pointer); a container's size is size_t(...), a narrower integer has its value in 64 bits, int64_t(...) of a signed one, and one of a type that is not known goes by the conversion. Each was size_t(...) until 2026-12-29, so that a log that goes by its arguments' types wrote 18446744073709551611 for -5, and a construction was given a number for a pointer
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

extern "C" int snprintf(char* buffer, size_t size, const char* format, ...);

int limit = 77;

template<typename T>
void digits(std::string& out, T value)
{
  if (value < 0)
  {
    out += "-";
    value = T(-value);
  }
  if (value >= 10)
    digits(out, T(value / 10));
  out += char('0' + int(value % 10));
}
void digits(std::string& out, float value) { out += value == 2.5f ? "two and a half" : "another"; }

void put(std::string& out, const char* rest) { out += rest; }
template<typename T, typename... Ts>
void put(std::string& out, const char* rest, const T& value, const Ts&... values)
{
  while (*rest != '%')
    out += *rest++;
  while (*rest != 'd' && *rest != 'u')
    ++rest;
  digits(out, value);
  put(out, rest + 1, values...);
}
// (by the arguments' types, whatever length the conversions have)
template<typename... Ts>
std::string logged(const char* format, const Ts&... values)
{
  std::string out;
  put(out, format, values...);
  return out;
}
// (as printf reads them)
template<typename... Ts>
std::string printed(const char* format, Ts... values)
{
  char text[200];
  snprintf(text, sizeof(text), format, values...);
  return text;
}

struct Uses { int count = 7; };
struct Record
{
  const char* text;
  int line;
  Uses* uses;
  constexpr Record(const char* t, const char*, int l, Uses* u) : text(t), line(l), uses(u) {}
};
long read(const char*, long* value) { return *value = 12; }
double half(const char*, double value) { return value / 2; }

struct Totals
{
  int64_t bytes = -70;
  int calls = -3;
  uint16_t parts = 9;
  float share = 2.5f;
  std::vector<int> cells = {1, 2, 3};
  std::vector<int>::size_type limit = 5;
  size_t count() const { return cells.size(); }
  std::string byType() const { return logged("%lld %lld %llu %lld %zu %zu %zu %lld", bytes, calls, parts, share, cells.size(), limit, count(), bytes - 1); }
  std::string byFormat() const { return printed("%lld %zu %zu %zu %zu %llu", (long long)bytes, cells.size(), limit, count(), cells.size() + limit * 2, (unsigned long long)parts); }
};
template<typename T>
std::string ofAny(const T& value, const std::vector<T>& values)
{
  return logged("%lld %zu %lld", value, values.size(), values[0] - value);
}

int main()
{
  static Uses uses;
  static constexpr Record record("[%s:%d] of %lld", "main.cpp", 40, &uses);
  Totals totals;
  std::map<int, int> sizes = {{1, -6}, {2, 8}};
  int less = -8;
  unsigned more = 4000000000u;
  auto rows = sizes.size();
  long value = 0;
  int failures = record.uses->count != 7 || record.line != 40 || read("%lld", &value) != 12 || value != 12 || half("%lld", -3) != -1.5 || half("%zd", less) != -4;
  failures += totals.byType() != "-70 -3 9 two and a half 3 5 3 -71";
  failures += totals.byFormat() != "-70 3 5 3 13 9";
  failures += ofAny<short>(3, {-4, 2}) != "3 2 -7";
  failures += logged("%lld %zd %lld %zu %td", sizes[1], std::ptrdiff_t(less) - 1, sizes.begin()->second, rows, std::ptrdiff_t(less)) != "-6 -9 -6 2 -8";
  failures += logged("%llu %lld %lld %zu", more, less > 0 ? less : -less * 2, -5, sizeof(record.line)) != "4000000000 16 -5 4";
  return failures;
}
