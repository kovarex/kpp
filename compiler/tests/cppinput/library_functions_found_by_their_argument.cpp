// cppinput: a function of the library's called bare, which C++ finds by its argument, is named as the library has it where that is another name (std::backInserter, std::lowerBound); a function of the program's of such a name, a namespace's or the class's own, stays the program's
#include <algorithm>
#include <iterator>
#include <memory>
#include <vector>

namespace shapes
{
struct Path { std::vector<int> points; };
int lower_bound(const Path& path, int least) { return path.points.front() < least ? 1000 : 2000; }
int max_element(const Path& path) { return int(path.points.size()) + 100; }
int first(const Path& path) { return lower_bound(path, 2) + max_element(path); }
}

class Solution
{
public:
  void Add(const std::vector<int>& path)
  {
    points.reserve(points.size() + path.size());
    copy(path.begin(), path.end(), back_inserter(points));
  }
  int From(int least) const { return int(lower_bound(points.begin(), points.end(), least) - points.begin()); }
  int Greatest() const { return *max_element(points.begin(), points.end()); }
  int Even() const { return count_if(2); }

private:
  int count_if(int divisor) const
  {
    int count = 0;
    for (int p : points)
      count += p % divisor == 0;
    return count;
  }
  std::vector<int> points;
};

int main()
{
  Solution solution;
  solution.Add({1, 3, 4});
  solution.Add({6, 9});
  if (solution.From(4) != 2 || solution.Greatest() != 9 || solution.Even() != 2)
    return 1;
  shapes::Path path{{1, 2}};
  return shapes::first(path) == 1102 && max_element(path) == 102 ? 0 : 2;
}
