// cppinput: after a source file's `using namespace std;` (which the converter removes: the library std is no namespace a
// directive opens in kpp), a name of the library written bare is converted as if `std::` were written before it: a type
// (`string`, `vector<int>`, `map<string, int>`, `unique_ptr<int[]>`), a function (`sort`, `max`, `to_string`,
// `make_unique<int[]>`) and the library's namespace chrono (`chrono::milliseconds`). A name of the program stays its own
// where C++ finds it first: a local (`count`, `list`), a class's member (Box's count), a function of the namespace around
// the call (shapes' three-argument max) and a member reached through `.` (`wait.count()`). Mantaflow's sources and
// Freestyle's say `using namespace std;`: until 2026-12-07 those names stayed bare, "not declared".
#include <algorithm>
#include <chrono>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace std;

namespace shapes
{
// (C++ finds this max first in the namespace, and not std's)
int max(int a, int b, int c) { return a > b ? (a > c ? a : c) : (b > c ? b : c); }

int widest(const vector<int>& sides) { return max(sides[0], sides[1], sides[2]); }
}

class Box
{
public:
  explicit Box(const string& name) : name(name) {}

  int total() const
  {
    int sum = count;
    for (int size : sizes)
      sum += size;
    return sum;
  }

  string name;
  vector<int> sizes;
  int count = 3;
};

int largest(const vector<int>& values)
{
  int best = 0;
  for (int value : values)
    best = max(best, value);
  return best;
}

int main()
{
  vector<int> values;
  values.push_back(3);
  values.push_back(1);
  values.push_back(2);
  sort(values.begin(), values.end());
  map<string, int> ages;
  ages["a"] = 1;
  string text = to_string(values[0]) + string("x");
  int count = 0;
  for (int value : values)
    count += value;
  unique_ptr<int[]> cells = make_unique<int[]>(3);
  cells[1] = 4;
  chrono::milliseconds wait(5);
  Box box("b");
  box.sizes.push_back(1);
  box.sizes.push_back(2);
  vector<int> list;
  list.push_back(7);
  bool same = text == "1x" && count == 6 && largest(values) == 3 && shapes::widest(values) == 3 && ages.size() == 1;
  return same && box.total() == 6 && cells[1] == 4 && wait.count() == 5 && list.size() == 1 && box.name == "b" ? 0 : 1;
}
