// cppinput: {fmt}'s calls with a literal format are text pieces (design.md 14), as a printf's are: OpenTTD's
// `fmt::format("{}.{}", name, version)`, and its Debug macro's `fmt::format(FMT_STRING(format_string) __VA_OPT__(,)
// __VA_ARGS__)`. The format's text between its fields is literals, each field its argument as the piece that writes it
// so (`{:08X}` hexUpper(x, 8), `{:4.1f}` alignRight(fixed(x, 1), 4), `{:->{}}` alignRight(x, width, '-')), and an
// enumeration's `{}` its number, as OpenTTD's formatter for enumerations writes it (core/format.hpp).
#include <string>

enum class Kind : uint8_t { Rail, Road, Water };

std::string last;

void Record(std::string &&message) { last = message; }

#define Report(format_string, ...) Record(fmt::format(FMT_STRING(format_string) __VA_OPT__(,) __VA_ARGS__))

int main()
{
  std::string name = "ai";
  int version = 3;
  unsigned value = 0xABCD;
  int minute = 7;
  double ratio = 12.345;
  Kind kind = Kind::Water;
  int failures = 0;
  if (fmt::format("{}.{}", name, version) != "ai.3") ++failures;
  if (fmt::format("{:08X} {:x}", value, value) != "0000ABCD abcd") ++failures;
  if (fmt::format("{:02}:{:02d}", minute, 30) != "07:30") ++failures;
  if (fmt::format("{:4.1f}%", ratio) != "12.3%") ++failures;
  if (fmt::format("kind {}", kind) != "kind 2") ++failures;
  if (fmt::format("+{:->{}}+", "", minute) != "+-------+") ++failures;
  if (fmt::format("{{{}}}", version) != "{3}") ++failures;
  if (fmt::format("{:<4}|{:>4}", name, version) != "ai  |   3") ++failures;
  Report("Building sign list");
  if (last != "Building sign list") ++failures;
  Report("tile {0} (0x{0:x}) of {1}", version, kind);
  if (last != "tile 3 (0x3) of 2") ++failures;
  return failures;
}
