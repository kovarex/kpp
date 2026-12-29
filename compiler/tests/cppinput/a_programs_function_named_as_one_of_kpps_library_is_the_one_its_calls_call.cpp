// cppinput: a function of the program's with the name of one of kpp's library, which C++'s std has none of: a call with
// an argument of std's is the program's, and kpp would find the library's too, by the argument ([basic.lookup.argdep]),
// so the function's namespace is written before it (until 2026-12-29 `toString(name)` was the library's `toString(const
// String&)`, without a word, and `eraseIf(list, isOdd)` was ambiguous).
#include <string>
#include <string_view>
#include <vector>

std::string toString(std::string_view text) { return "own " + std::string(text); }
std::string toString(bool value) { return value ? "yes" : "no"; }

template <typename List, typename What>
int eraseIf(List& from, What what)
{
  int left = 0;
  for (int value : from)
    left += what(value) ? 0 : 1;
  return left;
}
static bool isOdd(int value) { return value % 2 != 0; }

namespace app
{
  std::string toLower(std::string_view text) { return "app " + std::string(text); }
  std::string shown(const std::string& name) { return toLower(name); }
}
// The same name in two namespaces: each call is the one's that the name finds there.
namespace left
{
  std::string alignLeft(const std::string& text, int width) { return text + std::string(size_t(width), '<'); }
  std::string three(const std::string& text) { return alignLeft(text, 3); }
}
namespace right
{
  std::string alignLeft(const std::string& text, int width) { return std::string(size_t(width), '>') + text; }
  std::string three(const std::string& text) { return alignLeft(text, 3); }
}

template <typename T>
std::string twice(const T& value) { return toString(value) + toString(value); }

struct Named
{
  std::string name;
  std::string toString() const { return name; }
  std::string text() const { return toString(); } // (the class's own)
};

int main()
{
  const std::string name = "Name";
  std::vector<int> list{1, 2, 3, 4, 5};
  bool right = toString(name) == "own Name" && twice(name) == "own Nameown Name" && toString(list.empty()) == "no";
  right = right && eraseIf(list, isOdd) == 2;
  right = right && app::shown(name) == "app Name" && left::three(name) == "Name<<<" && ::right::three(name) == ">>>Name";
  right = right && Named{"n"}.text() == "n";
  return right ? 0 : 1;
}
