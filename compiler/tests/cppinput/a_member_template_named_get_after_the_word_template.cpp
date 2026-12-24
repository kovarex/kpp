// cppinput: a member template that C++ names after `template`, `settings.template get<0>()` or `Info::template get<T>()`, is
// the member, whose name nothing is written before: abseil's CompressedTuple and Blender's Any have a `get`, and where the
// program has no function of the name it was written `settings.std::get<0>()`. Where `using std::get;` or `using namespace
// std;` holds too, until 2026-12-23.
#include <cstdio>
#include <tuple>

template <typename... T>
struct Packed
{
  std::tuple<T...> all;
  template <int I>
  auto get() const { return std::get<I>(all) + 1; }
};

struct Sizes
{
  template <typename T>
  static int get() { return int(sizeof(T)); }
};

template <typename Info, typename T>
int sizeBy() { return Info::template get<T>(); }

template <typename Settings>
int first(const Settings& settings, const Settings* second)
{
  return settings.template get<0>() * 100 + second->template get<1>();
}

template <typename T>
int bare(const std::tuple<T, int>& pair)
{
  return get<1>(pair);
}

namespace hooks
{
using std::get;

template <typename Settings>
int last(const Settings& settings, const std::tuple<int, int>& pair)
{
  return settings.template get<1>() * 10 + get<1>(pair);
}
}

namespace all
{
using namespace std;

template <typename Settings>
int last(const Settings& settings, const tuple<int, int>& pair)
{
  return (&settings)->template get<1>() * 10 + get<0>(pair);
}
}

int main()
{
  Packed<int, short> packed{{4, 6}};
  int byPosition = first(packed, &packed);
  int byType = sizeBy<Sizes, double>();
  int found = bare(std::tuple<char, int>('a', 9));
  int ofUsing = hooks::last(packed, std::tuple<int, int>(1, 2));
  int ofDirective = all::last(packed, std::tuple<int, int>(1, 2));
  printf("%d %d %d %d %d\n", byPosition, byType, found, ofUsing, ofDirective);
  return 0;
}
