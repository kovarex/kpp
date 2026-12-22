// cppinput: std::basic_string and std::basic_string_view of char or wchar_t, alone or with the traits and the allocator
// that std::string has, are the library's String, WString and their views, the character type written by a macro too.
// (pugixml's `typedef std::basic_string<PUGIXML_CHAR, std::char_traits<PUGIXML_CHAR>, std::allocator<PUGIXML_CHAR> >
// string_t;` and its as_utf8 and as_wide: until 2026-12-22 "'std::basic_string' is not declared", 11 errors there.)
#include <map>
#include <string>
#include <string_view>
#include <vector>

#define XML_CHAR char
typedef std::basic_string<XML_CHAR, std::char_traits<XML_CHAR>, std::allocator<XML_CHAR> > string_t;

std::basic_string<char, std::char_traits<char>, std::allocator<char> > narrow(const std::basic_string<wchar_t, std::char_traits<wchar_t>, std::allocator<wchar_t> >& str)
{
  std::basic_string<char> result;
  for (wchar_t c : str)
    result.push_back(char(c));
  return result;
}

std::basic_string<wchar_t> wide(std::basic_string_view<char> str)
{
  std::basic_string<wchar_t, std::char_traits<wchar_t>> result;
  for (char c : str)
    result.push_back(wchar_t(c));
  return result;
}

int length(std::basic_string_view<char, std::char_traits<char>> text) { return int(text.size()); }

int main()
{
  string_t name = "node";
  std::vector<std::basic_string<char>> names;
  std::vector<std::basic_string<char, std::char_traits<char>, std::allocator<char>>> others;
  std::map<int, std::vector<std::basic_string<char, std::char_traits<char>>>> byId;
  names.push_back(name);
  others.push_back(name + "s");
  byId[3].push_back("three");
  bool same = narrow(wide(name)) == name && wide("ab").size() == 2;
  return same && names[0] == "node" && others[0] == "nodes" && byId[3][0] == "three" && length(name) == 4 ? 0 : 1;
}
