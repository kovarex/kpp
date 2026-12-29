// cppinput: so in a program whose operator<< is a template that takes any value, or whatever stands on its left (until
// 2026-12-29 `out += textOf(value)` in the first was a call of that operator itself, for the std::string).
#include <string>

static std::string textOf(int value) { return value == 1 ? "one" : "many"; }
static std::string textOf(const char* value) { return value[0] == 'd' ? "d!" : "?"; }

namespace values
{
template <typename T>
std::string& operator<<(std::string& out, const T& value)
{
  out += '<';
  return out += textOf(value);
}

static std::string made()
{
  std::string text;
  text << 1 << 2;
  text += " and ";
  text << "d";
  return text;
}
}

namespace anywhere
{
template <typename Out, typename T>
Out& operator<<(Out& out, const T& value)
{
  out.append(textOf(value));
  return out;
}

static std::string made()
{
  std::string text;
  text << 1 << 2;
  text += "d";
  text << "d";
  return text;
}
}

int main()
{
  if (values::made() != "<one<many and <d!")
    return 1;
  return anywhere::made() == "onemanydd!" ? 0 : 2;
}
