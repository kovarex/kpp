// cppinput: the using-directives of the library's literals (std::string_literals, std::string_view_literals, std::literals::string_literals) go, as the chrono ones do, and "text"s and "text"sv are the library's String and StringView of the text
#include <string>
#include <string_view>
using namespace std::string_literals;
static std::string joined(const std::string& a) { return a + " and "s + "more"s; }
template <typename T> int sized(T text) { return int(sizeof(T)) * 100 + int(text.size()); }
int main()
{
  using namespace std::literals::string_view_literals;
  using namespace std::string_view_literals;
  std::string_view view = "a\0b"sv;
  auto text = "c\0de"s;
  if (joined("some") != "some and more"s || view.size() != 3 || text.size() != 4)
    return 1;
  return sized("abc"sv) == int(sizeof(std::string_view)) * 100 + 3 && sized("abcd"s) == int(sizeof(std::string)) * 100 + 4 ? 0 : 2;
}
