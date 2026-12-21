// cppinput: a `*` width or precision that is an expression (Unreal's `"%*ls%ls", Depth * 2, TEXT(""), *Name`) is the
// piece's argument after the value, with the conversion's own rewrites in it: here a member's this-> and a function that
// only another name finds. A `*` precision's text was the source's, unconverted; a `*` width that is no name or number
// left the call ssprintf, which kpp has none of. The case compares each text with snprintf's.
#include <stddef.h>
#include <algorithm>
#include <string>
extern "C" int snprintf(char* buffer, size_t size, const char* format, ...);
static int failures = 0;
template <class... Values> void same(const std::string& pieces, const char* format, Values... values)
{
  char buffer[128];
  snprintf(buffer, sizeof(buffer), format, values...);
  failures += pieces != buffer;
}
class Tree
{
public:
  int indent(int extra) const { return this->depth + extra; }
  void write(const char* name, double value) const
  {
    same(ssprintf("%*s%s", depth * 2, "", name), "%*s%s", depth * 2, "", name);
    same(ssprintf("[%*s|%-*s]", indent(5), name, std::max(depth, 6), name), "[%*s|%-*s]", indent(5), name, std::max(depth, 6), name);
    same(ssprintf("[%.*s|%*.*s]", indent(-1), name, indent(4), depth - 1, name), "[%.*s|%*.*s]", indent(-1), name, indent(4), depth - 1, name);
    same(ssprintf("[%.*f|%*.*f|%0*d]", depth, value, indent(7), depth + 1, value, depth * 3, 42), "[%.*f|%*.*f|%0*d]", depth, value, indent(7),
         depth + 1, value, depth * 3, 42);
    same(ssprintf("[%*d|%0*d|%.*d]", -indent(4), 42, -6, 42, depth + 2, 42), "[%*d|%0*d|%.*d]", -indent(4), 42, -6, 42, depth + 2, 42);
    // (one printf call inside another's `*` width)
    same(ssprintf("%*d", int(ssprintf("%*d", indent(1), 7).size()) + 2, 9), "%*d", depth + 3, 9);
  }
  int depth = 3;
};
int main()
{
  Tree().write("abc", 2.71828);
  return failures;
}
