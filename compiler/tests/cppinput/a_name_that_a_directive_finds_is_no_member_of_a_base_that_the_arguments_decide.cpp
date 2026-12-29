// cppinput: a member of a base that a template's arguments decide hides no name that a using-directive finds ([temp.dep] 4): `min(a, b)`, `vector<T>`, `Item` and `limit` in `struct Box : Base<T>` are std's and lib's, though Base has all of them, and are written with their namespace. In `struct Row : Box<int>`, whose base is one instance, and in `struct Brought : Base<T>` with a using-declaration of each, they are Base's. Until 2026-12-30 they stayed bare in Box too, "not declared"
#include <algorithm>
#include <cstdio>
#include <vector>
using namespace std;

namespace lib
{
struct Item
{
  int v = 4;
};
inline int limit = 50;
inline int pick(int x)
{
  return 10 + x;
}
} // namespace lib
using namespace lib;

template <typename T>
struct Base
{
  T min(T a, T b) const { return a + b; }
  struct Item
  {
    int v = 900;
  };
  enum
  {
    vector = 5
  };
  int limit = 600;
  int pick(int x) const { return 700 + x; }
};
template <typename T>
struct Box : Base<T>
{
  T low(T a, T b) const { return min(a, b); }
  int many(T a) const
  {
    vector<T> all(4, a);
    return int(all.size());
  }
  int own(T x) const
  {
    Item item;
    return item.v + limit + pick(x);
  }
};
template <typename T>
struct Brought : Base<T>
{
  using typename Base<T>::Item;
  using Base<T>::limit;
  using Base<T>::pick;
  int own(T x) const
  {
    Item item;
    return item.v + limit + pick(x);
  }
};
struct Row : Box<int>
{
  int low(int a, int b) const { return min(a, b); }
  int own(int x) const
  {
    Item item;
    return item.v + limit + pick(x) + vector;
  }
};

int main()
{
  const Box<int> box;
  const Brought<int> brought;
  const Row row;
  printf("%d %d %d %d %d %d\n", box.low(4, 9), box.many(1), box.own(1), brought.own(1), row.low(4, 9), row.own(1));
  return box.low(4, 9) == 4 && box.many(1) == 4 && box.own(1) == 65 && brought.own(1) == 2201 && row.low(4, 9) == 13 && row.own(1) == 2206 ? 0 : 1;
}
