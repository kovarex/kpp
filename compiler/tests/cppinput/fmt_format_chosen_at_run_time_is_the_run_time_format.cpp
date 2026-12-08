// cppinput: {fmt}'s calls with a format chosen at run time are the library's run-time format (docs/stdlib/text.md,
// Run-time formats), which reads {fmt}'s grammar when it runs: Blender's translated texts, `fmt::format(fmt::runtime(
// TIP_("...")), values...)` std::formatRuntime(text, values...), whose fields a translation may reorder; its date
// formats' named fields, fmt::arg std::namedArgument; and its Format String node, whose pattern the user types:
// fmt::runtime_format_string a std::StringView, `fmt::format_to(out, format, values...)` std::formatRuntimeTo, the
// fmt::runtime(text) passed to one, a function's or a member function's, std::StringView(text), and the
// fmt::format_error it catches std::FormatError. A
// value of an enumeration is its number, as the program's format_as gave it to {fmt} (`i32(mode)`, by its underlying
// type), named too: the library's run-time format refuses an enumeration, as {fmt} does without one. Before, each
// stayed as it was, "'fmt' is not declared" in kpp's check.
#include <iterator>
#include <string>

const char *translate(const char *text) { return text; }

#define TIP_(text) translate(text)

enum class Mode { Idle, Busy };

int format_as(Mode mode) { return int(mode); }

std::string format_with(const fmt::runtime_format_string<> format, int value, int width)
{
  std::string out;
  try {
    fmt::format_to(std::back_inserter(out), format, value, width);
  }
  catch (const fmt::format_error &) {
    out = "invalid";
  }
  return out;
}

struct Sign
{
  std::string apply(const fmt::runtime_format_string<> format, int value) const { return fmt::format(format, value); }
};

std::string time_of(int hour, int minute, bool twelve)
{
  const char *time_format = twelve ? "{I}:{M:02} {p}" : "{H:02}:{M:02}";
  return fmt::format(fmt::runtime(time_format),
                     fmt::arg("H", hour),
                     fmt::arg("M", minute),
                     fmt::arg("I", hour % 12 == 0 ? 12 : hour % 12),
                     fmt::arg("p", hour < 12 ? TIP_("AM") : TIP_("PM")));
}

int main()
{
  int failures = 0;
  std::string name = "Suzanne";
  if (fmt::format(fmt::runtime(TIP_("{} has {} faces")), name, 500) != "Suzanne has 500 faces") ++failures;
  std::string reordered = "{1} von {0}";
  if (fmt::format(fmt::runtime(reordered), "Blender", 3) != "3 von Blender") ++failures;
  if (time_of(7, 5, false) != "07:05" || time_of(19, 30, true) != "7:30 PM") ++failures;
  std::string user = "{:>{}}";
  if (format_with(fmt::runtime(user), 42, 5) != "   42") ++failures;
  if (format_with(fmt::runtime(std::string("{:d")), 42, 5) != "invalid") ++failures;
  Sign sign;
  if (sign.apply(fmt::runtime(TIP_("{:+}")), 7) != "+7") ++failures;
  Mode mode = Mode::Busy;
  if (fmt::format(fmt::runtime(TIP_("mode {}")), mode) != "mode 1") ++failures;
  if (fmt::format(fmt::runtime(reordered), fmt::arg("m", Mode::Idle), mode) != "1 von 0") ++failures;
  if (fmt::format(fmt::runtime(std::string("{m:>3}")), fmt::arg("m", mode)) != "  1") ++failures;
  return failures;
}
