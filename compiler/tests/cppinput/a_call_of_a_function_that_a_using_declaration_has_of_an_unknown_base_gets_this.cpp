// cppinput: a call of a member function that the class has by a using-declaration of a base that only an instance knows, `using Base::same;` of a template parameter's class, is the object's, `this->same(other)`, also where a function outside the class has the name. Until 2026-12-30 the name stayed bare, which kpp takes for the function outside
#include <cstdio>

int same(int a)
{
  return a + 1000;
}

struct Counter
{
  int at = 3;
  bool same(const Counter& other) const { return at == other.at; }
  int same(int x) const { return at + x; }
  void next() { ++at; }
  static int limit() { return 9; }
};
template <typename Base>
class Walker : public Base
{
public:
  bool operator==(const Walker& other) const { return same(other); }
  int moved(int x)
  {
    next();
    auto twice = [&] { return same(x) + same(x); };
    return twice();
  }
  int outside(int x) const;
  int most() const { return limit(); }

protected:
  using Base::limit;
  using Base::next;
  using Base::same;
};
template <typename Base>
int Walker<Base>::outside(int x) const
{
  return same(x) + ::same(x);
}
template <typename Base>
class Hiding : public Base
{
  using Base::same;

public:
  int local(int x) const
  {
    using ::same;
    return same(x);
  }
  int variable(int x) const
  {
    auto same = [](int y) { return y * 2; };
    return same(x);
  }
};

int main()
{
  Walker<Counter> a, b;
  const bool equal = a == b;
  const int moved = a.moved(10);
  const Hiding<Counter> h;
  printf("%d %d %d %d %d %d %d\n", equal, moved, a == b, b.outside(1), b.most(), h.local(1), h.variable(4));
  return equal && moved == 28 && !(a == b) && b.outside(1) == 1005 && b.most() == 9 && h.local(1) == 1001 && h.variable(4) == 8 ? 0 : 1;
}
