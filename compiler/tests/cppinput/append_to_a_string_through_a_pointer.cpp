// cppinput: a std::string that a pointer points to appends with `+=` as a named one does (re2's tostring.cc,
// `*t += StringPrintf("\\x%02x", static_cast<int>(r));` of a `std::string* t`): kpp's String appends with `<<`,
// and `*t += x` was left as written, an operator String has not. Through a pointer parameter, a member, a const
// pointer and a reference to a pointer, a char and a number's text among the pieces; `*it += x` of a vector's
// iterator, as before.
#include <string>
#include <vector>

static void AppendHex(std::string* t, int r)
{
  *t += "\\x";
  *t += std::to_string(r);
}

struct Walker
{
  std::string* t_;

  void Add(char c) { *t_ += c; }
};

int main()
{
  std::string text;
  AppendHex(&text, 42);
  Walker w;
  w.t_ = &text;
  w.Add('!');
  std::string* const fixed = &text;
  *fixed += "a";
  std::string*& ref = w.t_;
  (*ref) += 'b';
  std::vector<std::string> words;
  words.push_back("x");
  auto it = words.begin();
  *it += "y";
  return text == "\\x42!ab" && words[0] == "xy" ? 0 : 1;
}
