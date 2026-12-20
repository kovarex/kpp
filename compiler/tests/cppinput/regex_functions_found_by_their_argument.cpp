// <regex>'s functions called bare, found by their std::regex argument with no using-declaration (OpenColorIO's
// FileRules.cpp, `return regex_match(path, reg);`): the library's. A program's own function of the name, which the
// call finds, stays the program's.
#include <regex>
#include <string>

struct Pattern { int size; };

namespace own
{
bool regex_match(const std::string& text, const Pattern& p) { return int(text.size()) == p.size; }
bool sized(const std::string& text) { return regex_match(text, Pattern{3}); }
}

static bool matches(const char* path, const std::string& pattern)
{
  const std::regex reg(pattern);
  return regex_match(path, reg);
}

static bool contains(const std::string& text, const std::string& pattern)
{
  const std::regex reg(pattern);
  std::smatch found;
  return regex_search(text, found, reg) && found.size() == 1;
}

int main()
{
  return matches("a.exr", ".*\\.exr") && !matches("a.exr.gz", ".*\\.exr") && contains("shot_acescg.exr", "acescg") &&
         own::sized("abc") && !own::sized("abcd") ? 0 : 1;
}
