// cppinput: the {fmt} fields that printf has no specifier for are the library's pieces of them, as OpenTTD writes them:
// `fmt::join(version, ".")` std::join(version, "."), `{:b}` and `{:0{}b}` std::binary(x) and std::binary(x, width),
// `{:.2s}` std::codePoints(text, 2) (that many code points, as {fmt} 11 counts them: --convert-fmt-version 11, OpenTTD's
// {fmt}), fmt::ptr(p) and a void pointer std::pointer(p), and the time's fields of fmt::gmtime(t) std::utcTime(t,
// pattern); in a macro's expansion (OpenTTD's Debug) too.
#include <string>
#include <vector>

struct Vehicle
{
  int index = 0;
};

std::string last;

void Record(std::string &&message) { last = message; }

#define Report(format_string, ...) Record(fmt::format(FMT_STRING(format_string) __VA_OPT__(,) __VA_ARGS__))

int main()
{
  std::vector<uint32_t> version{1, 2, 3};
  std::string name = "h\xc3\xa9llo";
  unsigned bits = 5;
  int width = 8;
  const char *iso = "en_GB";
  void *none = nullptr;
  Vehicle *vehicle = nullptr;
  int64_t epoch = 86400; // (a time_t)
  int failures = 0;
  if (fmt::format("{}.{}", name, fmt::join(version, ".")) != "h\xc3\xa9llo.1.2.3") ++failures;
  if (fmt::format("{:b} {:0{}b} {:#b}", bits, bits, width, bits) != "101 00000101 0b101") ++failures;
  if (fmt::format("{:.2s}|{:.2}|{:.3s}", name, name, iso) != "h\xc3\xa9|h\xc3\xa9|en_") ++failures;
  if (fmt::format("{} {}", fmt::ptr(vehicle), none) != "0x0 0x0") ++failures;
  if (fmt::format("{:%Y-%m-%d %H:%M:%S} (UTC)", fmt::gmtime(epoch)) != "1970-01-02 00:00:00 (UTC)") ++failures;
  if (fmt::format("crash{:%Y%m%d%H%M%S}", fmt::gmtime(epoch + 61)) != "crash19700102000101") ++failures;
  Report("set {} ({}) at {}", name, fmt::join(version, "."), fmt::ptr(vehicle));
  if (last != "set h\xc3\xa9llo (1.2.3) at 0x0") ++failures;
  return failures;
}
