// cppinput: format functions of a format that is any text, read when the program runs, pass their values on as {fmt}'s
// `vformat(format, make_format_args(values...))`, both written `::fmt::` where the functions' own namespace is an fmt too
// (OpenImageIO's Strutil::fmt::format and Strutil::sync::print, which its library's error messages go through): the
// library's run-time format, std::formatRuntime(format, values...), `fmt::vformat_to(out, format, ...)`
// std::formatRuntimeTo(out, format, values...) and `fmt::vprint(stream, format, ...);` std::print(stream,
// std::formatRuntime(format, values...)). The functions stay the templates they are, their calls as written. Before, each
// stayed as it was, "'fmt' is not declared" in kpp's check.
#include <cstdio>
#include <iterator>
#include <string>

namespace Strutil {

namespace fmt {
template<typename Str, typename... Args>
inline std::string format(const Str& fmt, Args&&... args)
{
    return ::fmt::vformat(fmt, ::fmt::make_format_args(args...));
}
}  // namespace fmt

template<typename... Args>
void append(std::string& out, const char* fmt, const Args&... args)
{
    ::fmt::vformat_to(std::back_inserter(out), fmt, ::fmt::make_format_args(args...));
}

template<typename Str, typename... Args>
void print(FILE* file, const Str& fmt, Args&&... args)
{
    ::fmt::vprint(file, fmt, ::fmt::make_format_args(args...));
}

// (its own namespace's fmt::format, which is no {fmt} call)
template<typename... Args>
std::string debug(const char* fmt, Args&&... args)
{
    return "debug: " + fmt::format(fmt, std::forward<Args>(args)...);
}

std::string header() { return fmt::format("{} of {:>3}", "header", 7); }

}  // namespace Strutil

class Input
{
 public:
  template<typename... Args> void errorfmt(const char *fmt, const Args &...args) const
  {
    message = Strutil::fmt::format(fmt, args...);
  }
  mutable std::string message;
};

std::string percent(const std::string &pattern, double share)
{
  return fmt::vformat(pattern, fmt::make_format_args(share));
}

std::string braces() { return fmt::vformat("{{}}", fmt::make_format_args()); }

int main()
{
  int failures = 0;
  std::string name = "render.exr";
  if (Strutil::fmt::format("Could not open \"{}\"", name) != "Could not open \"render.exr\"") ++failures;
  if (Strutil::fmt::format(std::string("{1}x{0}"), 2, 3) != "3x2") ++failures;
  std::string out = "a";
  Strutil::append(out, "{:03}{}", 7, 'b');
  if (out != "a007b") ++failures;
  if (Strutil::debug("{} tiles", 12) != "debug: 12 tiles") ++failures;
  if (Strutil::header() != "header of   7") ++failures;
  Input input;
  input.errorfmt("{} channels, {} expected", 5, 4);
  if (input.message != "5 channels, 4 expected") ++failures;
  input.errorfmt("no tiles");
  if (input.message != "no tiles") ++failures;
  if (percent("{:.1f}%", 12.25) != "12.2%") ++failures;
  if (braces() != "{}") ++failures;
  Strutil::print(stdout, "{} done\n", name);
  return failures;
}
