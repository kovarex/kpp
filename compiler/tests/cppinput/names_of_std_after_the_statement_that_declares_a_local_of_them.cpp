// cppinput: a local that the head of an `if`, a loop or a `switch` declares, or that a block inside the function does, is one
// to the end of that statement or block, after which a name of std's that a `using namespace std;` finds is std's again.
// Until 2026-12-23 each was one to the function's end, and `pair<int, int> made(1, 2);` after `if (auto pair = list.head)`
// stayed bare: "'pair' is not declared".
#include <algorithm>
#include <cstdio>
#include <functional>
#include <tuple>
#include <utility>
using namespace std;

struct Node { Node *next; int v; };
struct List { Node *head; };

static int sum(const List &list)
{
  int s = 0;
  if (auto pair = list.head) {
    s += pair->v;
  }
  else
    s += 7;
  pair<int, int> made(1, 2);
  for (auto tuple = list.head; tuple; tuple = tuple->next)
    s += tuple->v * 10;
  tuple<int, int> both(3, 4);
  while (int max = 5 - s % 5) {
    s += max;
    if (max == 5)
      break;
  }
  s = max(s, 1);
  switch (int min = s % 2) {
    case 0:
      s += 100 + min;
      break;
    default:
      s += 200 + min;
      break;
  }
  s = min(s, 5000);
  {
    int less = 4;
    s += less;
  }
  s += less<int>()(s, 5) ? 1 : 2;
  for (int swap : {1, 2})
    s += swap;
  int other = 6;
  swap(s, other);
  if (other > 2) {
    int get = other;
    s += get;
  }
  else
    s += get<1>(both);
  return s * 1000 + made.first + made.second + get<0>(both);
}

int main()
{
  Node b{nullptr, 5}, a{&b, 2};
  List list{&a}, none{nullptr};
  printf("%d %d\n", sum(list), sum(none));
  return 0;
}
