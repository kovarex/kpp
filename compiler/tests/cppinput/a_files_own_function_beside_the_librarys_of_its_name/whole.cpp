#include <algorithm>
#include <string>
#include <vector>
using namespace std;

struct Item
{
  int v;
};
static int min(int a, int b) { return (a < b ? a : b) + 100; }
static void sort(vector<Item>& items)
{
  std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.v < b.v; });
  items[0].v += 100;
}
static int find(const string& text, char c)
{
  int at = 500;
  for (char x : text)
  {
    if (x == c)
      return at;
    ++at;
  }
  return -1;
}
int whole()
{
  string s = "b", t = "a";
  if (min(3, 4) != 103 || min(1.5, 2.5) != 1.5 || min(s, t) != "a")
    return 1;
  vector<Item> items = {{3}, {1}, {2}};
  sort(items);
  vector<int> numbers = {3, 1, 2};
  sort(numbers.begin(), numbers.end());
  if (items[0].v != 101 || items[2].v != 3 || numbers[0] != 1 || numbers[2] != 3)
    return 2;
  return find(string("abc"), 'c') == 502 && find(numbers.begin(), numbers.end(), 2) - numbers.begin() == 1 ? 0 : 3;
}
