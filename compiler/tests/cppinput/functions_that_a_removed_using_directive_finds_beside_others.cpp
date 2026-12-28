// cppinput: a using-directive's namespace adds its functions of a name to the ones that C++ finds at the level where
// its names appear ([namespace.udir] 2 and 6): the file's own, another directive's, and those that the namespace itself
// names by a directive or a using-declaration. They are one overload set, from which a call's arguments, a function
// pointer's type and a template's arguments choose. So the name stays as it is written, and a private using-declaration
// of each stands where the directive does. A name of one namespace's functions alone is written qualified by it. Until
// 2026-12-28 every name was, so that a call took lib's functions alone, silently where one of them fits.
#include <cstdio>

constexpr int pick(int) { return 1; }
static int pick(char) { return 2; }

namespace lib
{
namespace inner { constexpr int pick(float) { return 3; } }
namespace other { constexpr int pick(bool) { return 4; } }
using namespace inner;
using other::pick;
inline namespace v1 { constexpr int pick(long) { return 5; } }
constexpr int pick(double) { return 6; }
template<typename T> int pick(T*) { return 7; }
constexpr int alone(double) { return 8; }
}

namespace second { constexpr int pick(unsigned) { return 9; } }

using namespace lib;
using namespace second;

#define PICK(value) (pick(value) + 0)

int global = pick(1) * 10 + pick(1.5);
int withDefault(int value = pick(1u)) { return value; }
static_assert(pick(1) == 1 && pick(1.5) == 6 && pick(1L) == 5 && alone(1) == 8);
template<int N> struct Number { static constexpr int value = N; };

struct Holder
{
  int member = pick(1);
  int other;
  Holder() : other(pick(1.5f)) {}
  int both() const { return pick(true) * 10 + pick(&other); }
};

template<typename T> int dependent(T value) { return pick(value); }
int called(int (*f)(int), int (*g)(double)) { return f(1) * 10 + g(1); }

int main()
{
  if (pick(1) != 1 || pick('a') != 2 || pick(1.5f) != 3 || pick(true) != 4 || pick(1L) != 5 || pick(1.5) != 6 || pick(1u) != 9)
    return 1;
  int value = 0;
  if (pick(&value) != 7 || pick<int>(&value) != 7)
    return 2;
  if (global != 16 || withDefault() != 9 || Number<pick(1)>::value != 1 || Number<pick(1.5)>::value != 6)
    return 3;
  if (Holder().member != 1 || Holder().other != 3 || Holder().both() != 47)
    return 4;
  if (dependent(1) != 1 || dependent(1.5) != 6 || dependent('a') != 2)
    return 5;
  if (PICK(1) != 1 || PICK(1.5) != 6)
    return 6;
  int (*pointer)(int) = pick;
  int (*another)(long) = &pick;
  if (pointer(1) != 1 || another(1) != 5 || called(pick, &pick) != 16)
    return 7;
  auto lambda = [](unsigned number) { return pick(number) * 10 + pick(2); };
  return lambda(1) == 91 ? 0 : 8;
}
