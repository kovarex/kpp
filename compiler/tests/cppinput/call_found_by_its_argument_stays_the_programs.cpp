// A bare call that C++ resolves to the program's function by its argument ([basic.lookup.argdep]) stays bare, where
// kpp finds it by the argument too: not the library's function of the name that a <cmath> call or a `using std::swap;`
// is written as otherwise, which takes the argument only through a conversion. Until 2026-12-12 `exp(angle)` was
// std::exp of the angle's double and `swap(a, b)` std::swap, silently (Blender's sky after sky_math.h moved into a
// namespace sky: `exp(-result)` of a sky::float4, its `sky::exp(float4)`).
#include <cmath>
#include <utility>
#include <vector>

namespace geo {
struct Angle {
  double v;
  operator double() const { return v; }
  friend double sqrt(Angle a) { return a.v + 100.0; }
};
inline double exp(Angle a) { return a.v + 41.0; }
inline double cos(const Angle* a) { return a->v + 7.0; }

struct Box {
  int v;
  int swaps = 0;
};
inline void swap(Box& a, Box& b) {
  std::swap(a.v, b.v);
  a.swaps++;
  b.swaps++;
}
}  // namespace geo

struct Turn : geo::Angle {};

namespace sky {
struct V4 {
  double v;
  operator double() const { return v; }
};
inline V4 operator-(V4 a) { return V4{-a.v}; }
inline V4 exp(V4 a) { return V4{a.v + 41.0}; }
}  // namespace sky

// The class named through a using-declaration, an `auto` local's initializer, an array's element and a container's
// element (the container's template argument is the argument's class too).
namespace app {
using sky::V4;

class Holder {
 public:
  double Get() const
  {
    V4 result{1.0};
    const auto negated = -result;
    V4 pair[2] = {V4{2.0}, V4{3.0}};
    std::vector<V4> list = {V4{2.0}};
    return double(exp(-result)) + double(exp(negated)) + double(exp(pair[1])) + double(exp(list[0]));
  }
};
}  // namespace app

// One the program's function cannot take stays the library's: two pointers, and two containers, of a class whose
// namespace swaps two of the class (oneTBB's concurrent_queue, nlohmann::json's array_t), in a member swap.
namespace pool {
struct Rep {
  int n;
};
inline void swap(Rep& a, Rep& b) { std::swap(a.n, b.n); }

class Queue {
 public:
  Rep* rep = nullptr;
  std::vector<Rep> items;
  void swap(Queue& other)
  {
    using std::swap;
    swap(rep, other.rep);
    swap(items, other.items);
  }
};
inline void swap(Queue& a, Queue& b) { a.swap(b); }
}  // namespace pool

double Sum(const geo::Angle& angle, double d) {
  Turn turn;
  turn.v = 2.0;
  return exp(angle) + sqrt(turn) + cos(&angle) + exp(d) + sqrt(d);
}

int main() {
  geo::Angle angle{1.0};
  double s = Sum(angle, 0.0);
  geo::Box a{1}, b{2};
  using std::swap;
  swap(a, b);
  int x = 1, y = 2;
  swap(x, y);
  pool::Rep r1{1}, r2{2};
  pool::Queue q1, q2;
  q1.rep = &r1;
  q2.rep = &r2;
  q1.items.push_back(pool::Rep{5});
  swap(q1, q2);
  app::Holder holder;
  return s == 42.0 + 102.0 + 8.0 + 1.0 + 0.0 && a.v == 2 && a.swaps == 1 && x == 2 && holder.Get() == 40.0 + 40.0 + 44.0 + 43.0 &&
                 q1.rep->n == 2 && q2.items.size() == 1 ? 0 : 1;
}
