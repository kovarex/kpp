// cppinput: `+=` on a std::string that the code names bare, through a `using std::string;` or a `using namespace std;`,
// is `<<` as one named std::string is. Blender's Freestyle (`string _space;`, `_space += "  ";`) and its shader tool.
#include <cstdio>
#include <string>
#include <vector>

namespace text {
using std::string;

struct Printer {
  string space;
  void deeper() { space += "  "; }
};

static string joined(const std::vector<string> &parts)
{
  string out;
  for (size_t i = 0; i < parts.size(); i++) {
    out += parts[i] + ".";
  }
  return out;
}
}  // namespace text

using namespace std;

static void append(string &to, const string *from, int count)
{
  to += *from;
  to += count > 2 ? "!" : "?";
  to += (unsigned char)('0' + count);
  vector<string> lines(2);
  lines[1] += to;
  to = lines[1];
}

// (a string of the program's own keeps its +=)
namespace own {
struct string {
  int length = 0;
  string &operator+=(const char *) {
    length++;
    return *this;
  }
};

static int counted()
{
  string s;
  s += "a";
  s += "b";
  return s.length;
}
}  // namespace own

int main()
{
  text::Printer printer;
  printer.deeper();
  printer.deeper();
  vector<string> parts;
  parts.push_back("one");
  parts.push_back("two");
  string all = text::joined(parts);
  append(all, &printer.space, 3);
  printf("%s|%d\n", all.c_str(), own::counted());
  return 0;
}
