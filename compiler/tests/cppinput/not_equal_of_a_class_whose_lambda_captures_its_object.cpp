// A class whose member functions have lambdas that capture the object, `[this]`: its operator!=, and its nested classes',
// go as any class's do (`a != b` is `!(a == b)` in kpp). The passes that read the converted text took `this` for the
// object, as kpp's own files have it, where `[this]` is an error: the parse left the class there, and until 2026-12-22 its
// operators stayed, an error in kpp, with no line for review (abseil's raw_hash_set.h, both iterators of its hash tables).
#include <cstdio>

template<class Element>
class Table
{
public:
  class Iterator
  {
  public:
    explicit Iterator(const Element* at) : at_(at) {}
    Iterator& operator++()
    {
      ++at_;
      return *this;
    }
    const Element& operator*() const { return *at_; }
    friend bool operator==(const Iterator& a, const Iterator& b) { return a.at_ == b.at_; }
    friend bool operator!=(const Iterator& a, const Iterator& b) { return !(a == b); }

  private:
    const Element* at_;
  };

  Iterator begin() const { return Iterator(elements_); }
  Iterator end() const { return Iterator(elements_ + 3); }

  template<class F>
  static void forEachSlot(int count, F f)
  {
    for (int i = 0; i < count; ++i)
      f(i);
  }

  void fill(Element first)
  {
    forEachSlot(3, [&, this](int i) {
      if (i < 3)
        this->elements_[i] = first + i;
    });
  }

  Element sum() const
  {
    Element all = 0;
    auto add = [this, &all](int i) { all += elements_[i]; };
    forEachSlot(3, add);
    return all;
  }

  bool operator==(const Table& other) const { return sum() == other.sum(); }
  bool operator!=(const Table& other) const { return !(*this == other); }

private:
  Element elements_[3] = {};
};

int main()
{
  Table<int> a, b;
  a.fill(1);
  int seen = 0;
  for (Table<int>::Iterator i = a.begin(); i != a.end(); ++i)
    seen = seen * 10 + *i;
  bool unlike = a != b;
  b.fill(1);
  printf("%d %d %d %d\n", seen, unlike, a != b, a.sum());
  return seen == 123 && unlike && a == b ? 0 : 1;
}
