// A class template and its partial specializations, each with an operator== and != defined below it: each != goes with its
// own class's ==. The classes were one for the conversion, by their one name, whose operators it left as they were: until
// 2026-12-22 the declarations stayed (a TODO line each), an error in kpp (Imath's Box<V>, Box<Vec2<T>> and Box<Vec3<T>>).
// A definition may name the parameters unlike its class, and a specialization without an operator== has its != made one.
#include <cstdio>

template<class T>
struct Vec2
{
  T x, y;
  bool operator==(const Vec2& other) const { return x == other.x && y == other.y; }
  bool operator!=(const Vec2& other) const { return x != other.x || y != other.y; }
};

template<class V>
class Box
{
public:
  Box(V low, V high) : min(low), max(high) {}
  bool operator==(const Box<V>& src) const;
  bool operator!=(const Box<V>& src) const;
  V min, max;
};

template<class V>
bool Box<V>::operator==(const Box<V>& src) const
{
  return (min == src.min && max == src.max);
}

template<class V>
bool Box<V>::operator!=(const Box<V>& src) const
{
  return (min != src.min || max != src.max);
}

template<class T>
class Box<Vec2<T>>
{
public:
  Box(Vec2<T> low, Vec2<T> high) : min(low), max(high) {}
  bool operator==(const Box<Vec2<T>>& src) const;
  bool operator!=(const Box<Vec2<T>>& src) const;
  Vec2<T> min, max;
  int uses = 0;
};

template<class T>
bool Box<Vec2<T>>::operator==(const Box<Vec2<T>>& src) const
{
  return (min == src.min && max == src.max);
}

template<class T>
bool Box<Vec2<T>>::operator!=(const Box<Vec2<T>>& src) const
{
  return (min != src.min || max != src.max);
}

struct End
{
  int at;
};

template<class T>
class Box<T*>
{
public:
  explicit Box(T* first) : at(first) {}
  bool operator!=(const End& end) const;
  T* at;
};

template<class T>
bool Box<T*>::operator!=(const End& end) const
{
  return *at != end.at;
}

int main()
{
  Box<int> a(1, 2), b(1, 3);
  Vec2<int> low{1, 2}, high{3, 4}, higher{3, 5};
  Box<Vec2<int>> c(low, high), d(low, higher);
  int three = 3;
  Box<int*> e(&three);
  printf("%d %d %d %d %d %d\n", a != b, a != a, c != d, c != c, e != End{3}, e != End{4});
  return a != b && !(a != a) && c != d && !(c != c) && !(e != End{3}) && e != End{4} ? 0 : 1;
}
