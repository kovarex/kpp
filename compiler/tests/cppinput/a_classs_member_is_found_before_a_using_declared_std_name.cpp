// cppinput: a bare name in a member function that the class declares is the member, not the std name of a using-declaration
// outside the function (OpenEXR's DeepCompositing, whose file says `using std::sort;` and which calls its own sort); a
// using-declaration in the function's body is found first, and outside the class the name is std's
#include <algorithm>
#include <vector>

using std::sort;
using std::vector;

class Samples
{
public:
  vector<int> values{3, 1, 2};
  int sorted = 0;
  void sort(int* first, int* last) { sorted += int(last - first); }
  void own() { sort(values.data(), values.data() + 3); }
  void outside();
  void library()
  {
    using std::sort;
    sort(values.data(), values.data() + 3);
  }
};

void Samples::outside() { sort(&values[0], &values[0] + 3); }

int main()
{
  Samples s;
  s.own();
  s.outside();
  if (s.sorted != 6 || s.values[0] != 3)
    return 1;
  s.library();
  if (s.sorted != 6 || s.values[0] != 1 || s.values[2] != 3)
    return 2;
  vector<int> v{5, 4};
  sort(v.begin(), v.end());
  return v[0] == 4 ? 0 : 3;
}
