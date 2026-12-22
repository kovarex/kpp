// cppinput: overloads whose parameters differ in the library's types alone, defined out of their namespace: each definition gets the default arguments of its own declaration (OpenImageIO's Strutil::split; the converter, which reads none of the library, gave one definition those of both and the other none)
#include <cstdio>
#include <string>
#include <vector>
namespace text
{
void put(const std::vector<int>& values, const char* separator = " ");
void put(const std::vector<std::string>& values, const char* separator = "; ");
int lengthOf(std::string value, int more = 1);
int lengthOf(std::vector<int> value, int more = 10);
int uses()
{
  put(std::vector<int>{1, 2, 3});
  put(std::vector<std::string>{"a", "b"});
  put(std::vector<std::string>{"c", "d"}, "-");
  return lengthOf(std::string("abc")) * 1000 + lengthOf(std::vector<int>{4, 5});
}
} // namespace text
int text::lengthOf(std::vector<int> value, int more)
{
  return int(value.size()) + more;
}
int text::lengthOf(std::string value, int more)
{
  return int(value.size()) + more;
}
void text::put(const std::vector<std::string>& values, const char* separator)
{
  for (const std::string& v : values)
    printf("%s%s", v.c_str(), separator);
  printf("\n");
}
void text::put(const std::vector<int>& values, const char* separator)
{
  for (int v : values)
    printf("%d%s", v, separator);
  printf("\n");
}
int main()
{
  const int all = text::uses();
  printf("%d\n", all);
  return 0;
}
