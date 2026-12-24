// cppinput: whether a class derived from a virtual operator!='s class overrides == or != is read by name, an alias
// by the type it names: Freestyle's `typedef __point_iterator<...> iterator;` is no base of mantaflow's `class
// Iterator : iterator<InputIteratorTag, T>` (a base with template arguments is no plain alias), whose name Freestyle's
// own Iterator, a base of iterators that override ==, shares; nor is a class derived from a template parameter
// (mixed::Iterator, any class's base) one whose override counts, where that takes another type than the base's ==
// (an override takes its base function's types), and a parameter's type named by an alias of its class is the type
// that alias names (mixed::Iterator's Self is another). So the != of __point_iterator goes, made the == its == was written
// through. (Each alias's every name counted, until the converter kept nine such in Blender.)
template<class T> struct iterator
{
  T value{};
};

namespace mantaflow
{
template<class T> class Iterator : public iterator<T>
{
};
}

namespace mixed
{
template<class Base> class Iterator : public Base
{
public:
  typedef Base Self;
  using Base::Base;
};
}

namespace freestyle
{
class Iterator
{
public:
  virtual ~Iterator() {}
};

class Nested : public Iterator
{
public:
  virtual bool operator==(const Nested& it) const = 0;
  virtual bool operator!=(const Nested& it) const { return !(*this == it); }
};

class IndexIterator : public Nested
{
public:
  explicit IndexIterator(int index) : index(index) {}
  bool operator==(const Nested& it) const override
  {
    const IndexIterator* other = dynamic_cast<const IndexIterator*>(&it);
    return other && other->index == index;
  }

private:
  int index;
};

template<class Traits> class point_iterator
{
public:
  typedef point_iterator<Traits> Self;
  explicit point_iterator(int at) : at(at) {}
  virtual ~point_iterator() {}

  virtual bool operator!=(const Self& b) const { return at != b.at; }
  virtual bool operator==(const Self& b) const { return !(*this != b); }

private:
  int at;
};

struct Traits
{
};

class Curve
{
public:
  typedef point_iterator<Traits> iterator;
};
}

int main()
{
  freestyle::Curve::iterator a(1), b(1), c(2);
  if (a != b || !(a != c) || !(a == b) || a == c)
    return 1;
  freestyle::IndexIterator i(1), j(1), k(2);
  if (i != j || !(i != k))
    return 2;
  mixed::Iterator<freestyle::IndexIterator> n(1);
  if (n != i)
    return 3;
  mantaflow::Iterator<int> m;
  return m.value;
}
