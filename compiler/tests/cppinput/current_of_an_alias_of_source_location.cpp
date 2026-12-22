// cppinput: `X::current()` of an alias of std::source_location, qualified or not, the default of a parameter, is the
// caller's location, `caller`, as std::source_location::current() is (toml11's `using source_location =
// std::source_location;` in its namespace cxx, in Blender's tree). It was left as written, and kpp's CallerLocation has no
// such function: "a call that did not resolve". `current` of a class that is no alias of it stays a call.
#include <cstdio>
#include <source_location>

namespace cxx
{
using source_location = std::source_location;
inline int lineOf(const source_location &loc) { return int(loc.line()); }
}

// (a class of the alias's name in another namespace, without a `current`)
namespace file
{
struct source_location
{
  int line = 7;
};
}

template<typename T> struct Result
{
  T value;
  int askedAt = 0;
  T &unwrap(cxx::source_location loc = cxx::source_location::current())
  {
    askedAt = cxx::lineOf(loc);
    return value;
  }
};

// (the declaration goes, its default carried to the definition)
typedef cxx::source_location Where;
int lineHere(int x, Where where = Where::current());
int lineHere(int x, Where where) { return x + int(where.line()); }

struct Clock
{
  static int current() { return 5; }
};
using Timer = Clock;

int main()
{
  Result<int> a{3}, b{4};
  int sum = a.unwrap();
  sum += b.unwrap();
  int first = lineHere(0);
  int second = lineHere(100);
  int lines = b.askedAt - a.askedAt;
  int own = file::source_location().line;
  printf("%d %d %d %d %d\n", sum, lines, second - first, Timer::current(), own);
  return 0;
}
