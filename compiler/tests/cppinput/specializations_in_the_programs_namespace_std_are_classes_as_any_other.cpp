// cppinput: a specialization of the library's class template that the program writes in a namespace std of its own is a
// class as any other: with private members it is a class in kpp, its members are converted, its own name in it is the
// library's of the class, and its members may be defined after it in the block. The converter took the block's braces away
// and left the classes in it as C++ has them, `struct std::CommonTypeOf<...> { private: ... };`, which kpp refuses, and left
// a block that defines a member too as it was.
// found by Blender (GMP's gmpxx.h, whose common_type has a private typedef)
#include <cstddef>
#include <cstdio>
#include <functional>
#include <limits>
#include <type_traits>

template <class T, class U> struct Expression {
  T value;
};

struct Half {
  int bits;
};

namespace std {
template <class T, class U, class V, class W> struct common_type<Expression<T, U>, Expression<V, W>> {
 private:
  typedef typename conditional<(sizeof(T) > sizeof(V)), T, V>::type X;

 public:
  typedef Expression<X, X> type;
};

template <class T, class U> struct hash<Expression<T, U>>;

template <class T, class U> struct hash<Expression<T, U>> {
 public:
  hash() = default;
  hash(const hash &other) : seed(other.seed + 1) {}
  ~hash() { ended++; }
  hash &operator=(const hash &other)
  {
    seed = other.seed + 10;
    return *this;
  }
  size_t operator()(const Expression<T, U> &e) const;
  static int calls;
  static int ended;

 private:
  int seed = 3;
};

template <class T, class U> int hash<Expression<T, U>>::calls = 0;
template <class T, class U> int hash<Expression<T, U>>::ended = 0;

template <class T, class U> size_t hash<Expression<T, U>>::operator()(const Expression<T, U> &e) const
{
  size_t hash = std::hash<T>()(e.value);
  calls++;
  return hash + seed;
}

template <> class numeric_limits<Half> {
 public:
  static constexpr bool is_specialized = true;
  static Half max() { return Half{0x7bff}; }
  static Half min();
};

inline Half numeric_limits<Half>::min()
{
  return Half{0x0400};
}
}  // namespace std

int main()
{
  std::common_type_t<Expression<char, int>, Expression<int, char>> e{5};
  static_assert(std::is_same_v<decltype(e.value), int>);
  using Hash = std::hash<Expression<int, char>>;
  const size_t plain = std::hash<int>()(4);
  int given[3];
  {
    Hash first;
    Hash second(first);
    Hash third;
    third = second;
    given[0] = int(first(Expression<int, char>{4}) - plain);
    given[1] = int(second(Expression<int, char>{4}) - plain);
    given[2] = int(third(Expression<int, char>{4}) - plain);
  }
  printf("%d %d %d %d %d %d\n", e.value, given[0], given[1], given[2], Hash::calls, Hash::ended);
  printf("%d %d\n", std::numeric_limits<Half>::max().bits, std::numeric_limits<Half>::min().bits);
  return given[2] == 14 && Hash::ended == 3 ? 0 : 1;
}
