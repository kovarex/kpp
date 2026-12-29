// cppinput: a raw string literal in a group that one configuration alone has (`#ifdef NDEBUG`) keeps its text where the
// conversions for debug and for release are made one, in a branch of `if constexpr (config::debug)`: its quotes and its
// braces are no code's, its lines are not indented with the branch, and two that differ by white space alone are two.
// Until 2026-12-29 the lines of one in a block of the group moved by two spaces, without a word, and one of several lines
// elsewhere in it made the two conversions refuse to become one.
#include <cstdio>

static bool same(const char *a, const char *b)
{
  for (; *a && *a == *b; ++a)
    ++b;
  return *a == *b;
}

#ifdef NDEBUG
static const char *built() { return R"(release (
"
)"; }
#else
static const char *built() { return R"(debug {
  '
)"; }
#endif

#ifndef NDEBUG
static const char *checks[] = {"one", R"(two }
2)"};
#endif

static const char *shader()
{
  const char *text = "";
#ifndef NDEBUG
  text = R"(#version 330
  void main() { /* "
    #if 0


  }
#endif)";
#else
  text = R"(#version 330
void main() { /* "
  #if 0


}
#endif)";
#endif
  return text;
}

static int found_in(const char *text)
{
  int found = 0;
#ifndef NDEBUG
  if (text)
  {
    found = same(text, R"x(a
 b)x");
  }
#endif
  return found;
}

int main()
{
#ifndef NDEBUG
  if (!same(built(), "debug {\n  '\n") || !same(checks[1], "two }\n2"))
    return 1;
  if (!same(shader(), "#version 330\n  void main() { /* \"\n    #if 0\n\n\n  }\n#endif"))
    return 2;
  if (found_in("a\n b") != 1)
    return 3;
#else
  if (!same(built(), "release (\n\"\n") || !same(shader(), "#version 330\nvoid main() { /* \"\n  #if 0\n\n\n}\n#endif") || found_in("a\n b") != 0)
    return 4;
#endif
  printf("%s%s\n", built(), shader());
  return 0;
}
