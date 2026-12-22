// cppinput: a friend function that its class defines under a name of the library, begin, end, abs, size: the name it declares is written as it is, also under `using namespace std;` and a using-directive of a namespace that has a function of the name
#include <cmath>
#include <iterator>
using namespace std;
namespace lib
{
  struct Other { int v = 1; };
  int weight(const Other& other) { return other.v; }
}
namespace app
{
  using namespace lib;
  class Names
  {
  public:
    void add(int v) { items[count++] = v; }

  private:
    friend const int* begin(const Names& names) { return names.items; }
    friend auto end(const Names& names) { return names.items + names.count; }
    friend int abs(const Names& names) { return names.count * 10; }
    friend int size(const Names& names) { return names.count; }
    friend int weight(const Names& names) { return names.count * 100; }
    int items[4] = {};
    int count = 0;
  };
}
int main()
{
  app::Names names;
  names.add(3);
  names.add(4);
  int sum = 0;
  for (int v : names)
    sum += v;
  return sum == 7 && abs(names) == 20 && size(names) == 2 && weight(names) == 200 && lib::weight(lib::Other()) == 1 ? 0 : 1;
}
