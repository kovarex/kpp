// cppinput: a call of a function of std's by its bare name whose argument is of a template's type: C++ looks for the name in
// the namespace of each instance's argument too, and there the program has functions of its own (ceres' sqrt of a Jet, Eigen's
// swap of a matrix). The call stays bare, below a `using std::NAME;` in a block around it: the source's, one that a macro
// writes, or one that the conversion writes. Until 2026-12-22 it was written std::sqrt(x) for every instance: an error where
// the library's takes no such argument, and, silently, std::swap, std::max and std::end where it does. A call whose arguments
// are known stays the library's or the program's.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <utility>

#define USING_STD(FUNC) using std::FUNC;

namespace jets
{
struct Jet
{
  double a;
  bool operator<(const Jet& other) const { return a < other.a; }
};
inline Jet sqrt(const Jet& x) { return Jet{x.a + 100}; }
inline Jet cos(const Jet& x) { return Jet{x.a + 200}; }
inline Jet hypot(const Jet& x, const Jet& y) { return Jet{x.a * 100 + y.a}; }
inline const Jet& max(const Jet& x, const Jet& y) { return x.a < y.a ? x : y; }
inline void swap(Jet& x, Jet& y)
{
  const double t = x.a;
  x.a = y.a + 1000;
  y.a = t + 1000;
}
class Box
{
public:
  explicit Box(int side) : side(side) {}
  int side;
  friend int abs(const Box& box) { return box.side * 3; }
};
struct Row
{
  int cells[4];
};
inline const int* begin(const Row& row) { return row.cells; }
inline const int* end(const Row& row) { return row.cells + 3; }
}

namespace numbers
{
double hypot(double x) { return x; } // (hides C's from the calls below, not std's)

template<typename T> T sqrt(const T& x)
{
  USING_STD(sqrt);
  return sqrt(x);
}
template<typename T> T root(const T& x)
{
  using std::sqrt;
  if (x < T{0})
  {
    return x;
  }
  return sqrt(x);
}
template<typename T> T cosine(const T& x) { return cos(x); }
template<typename T> T length(const T& x, const T& y)
{
  using std::hypot;
  return hypot(x, y);
}
template<typename T> void exchange(T& a, T& b)
{
  using std::swap;
  swap(a, b);
}
template<typename T> T larger(const T& a, const T& b)
{
  using std::max;
  const double known = max(1.5, 2.5);
  return known > 2 ? max(a, b) : a;
}
template<typename T> int size(const T& x)
{
  using std::abs;
  return abs(x);
}
template<typename Cells> int sum(const Cells& cells)
{
  using std::begin;
  using std::end;
  int all = 0;
  for (auto cell = begin(cells); cell != end(cells); ++cell)
    all += *cell;
  return all;
}
template<typename T> struct Holder
{
  T value;
  T rooted() const
  {
    using std::sqrt;
    return sqrt(value);
  }
};
double plain(double x)
{
  using std::sqrt;
  return sqrt(x);
}
}

int main()
{
  using jets::Jet;
  const double four = numbers::sqrt(4.0), jetFour = numbers::sqrt(Jet{4}).a;
  printf("%g %g\n", four, jetFour);
  const double nine = numbers::root(9.0), jetNine = numbers::root(Jet{9}).a;
  printf("%g %g\n", nine, jetNine);
  const double one = numbers::cosine(0.0), jetOne = numbers::cosine(Jet{1}).a;
  printf("%g %g\n", one, jetOne);
  const double five = numbers::length(3.0, 4.0), jetFive = numbers::length(Jet{3}, Jet{4}).a;
  printf("%g %g\n", five, jetFive);
  double a = 1, b = 2;
  numbers::exchange(a, b);
  Jet c{1}, d{2};
  numbers::exchange(c, d);
  printf("%g %g %g %g\n", a, b, c.a, d.a);
  const double large = numbers::larger(1.0, 2.0), jetLarge = numbers::larger(Jet{1}, Jet{2}).a;
  printf("%g %g\n", large, jetLarge);
  const int less = numbers::size(-3), boxSize = numbers::size(jets::Box(5));
  printf("%d %d\n", less, boxSize);
  const int cells[4] = {1, 2, 3, 4};
  const int all = numbers::sum(cells), rowSum = numbers::sum(jets::Row{{1, 2, 3, 4}});
  printf("%d %d\n", all, rowSum);
  const double held = numbers::Holder<double>{16}.rooted(), jetHeld = numbers::Holder<Jet>{Jet{16}}.rooted().a;
  printf("%g %g %g\n", held, jetHeld, numbers::plain(25));
  return 0;
}
