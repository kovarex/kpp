// cppinput: a local or a parameter with the name of a std name that the file's own using-declaration brings is the local,
// at each of its uses, as C++ finds it first (abseil's variant.h: `using std::variant;`, and a function template's
// parameter variant: `std::forward<Variant>(variant)` was written `std::forward<Variant>(std::Variant)`). Not where the
// name is the type of that very declaration, `string string`, nor in a block with a using-declaration of its own, which
// hides the parameter there, and not after the local's block.
#include <algorithm>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace lib
{
using std::map;
using std::pair;
using std::string;
using std::swap;
using std::vector;

template <typename Vector> int sum(Vector&& vector)
{
  int total = 0;
  for (int v : std::forward<Vector>(vector))
    total += v;
  return total;
}
int length(string string) { return int(string.size()); }
int locals()
{
  pair<int, int> pair{3, 4};
  int total = pair.first * 10 + pair.second;
  {
    vector<int> vector(2, 5);
    total = total * 10 + int(vector.size()) + vector[1];
  }
  vector<int> after(3);
  auto [map, string] = std::make_pair(1, 2);
  return total * 100 + int(after.size()) * 10 + map + string;
}
int blocks(int swap)
{
  int a = 1, b = 2;
  {
    using std::swap;
    swap(a, b);
  }
  return swap * 100 + a * 10 + b;
}
int captured()
{
  auto count = [vector = 6](int map) { return vector * 10 + map; };
  vector<int> two(2);
  return count(3) * 10 + int(two.size());
}
}

int main()
{
  std::vector<int> v = {1, 2, 3};
  bool same = lib::sum(v) == 6 && lib::length("four") == 4 && lib::locals() == 34733 && lib::blocks(7) == 721 && lib::captured() == 632;
  return same ? 0 : 1;
}
