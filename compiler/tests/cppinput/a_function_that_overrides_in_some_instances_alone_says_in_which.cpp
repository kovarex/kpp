// cppinput: a function of a class template with a base that the template's argument chooses overrides a virtual function in
// the instances alone whose base has it, and C++ says nothing about it: the conversion writes
// `override(std::isBaseOf<Collector, This>)` with the classes that declare the function, `override` where every instance of
// the program overrides one, and nothing where none does. Unreal's SListView<ItemType> has a base that the item's traits
// choose, FGCObject or an empty class, and two of FGCObject's functions; kpp had no spelling for them.
namespace gc
{
  class Collector
  {
  public:
    virtual ~Collector() {}
    virtual int collect(int n) const { return n; }
    virtual int twice(int n) const { return 2 * n; }
    virtual int operator()(int n) const { return 3 * n; }
  };
}

class Named
{
public:
  virtual ~Named() {}
  virtual int collect(int n) const { return 7 * n; }
};

class Plain
{
};

template<typename T> struct Traits { using Base = Plain; };
template<> struct Traits<int> { using Base = gc::Collector; };
template<> struct Traits<short> { using Base = Named; };

class Row
{
public:
  virtual ~Row() {}
  virtual int rows() const { return 1; }
};

namespace views
{
  // (another class of the name, so that the global one is written `::Named`)
  class Named
  {
  };

  template<typename T>
  class List : public Row, public Traits<T>::Base
  {
  public:
    virtual int collect(int n) const { return n + 10; }
    int twice(int n) const;
    int operator()(int n) const { return n + 30; }
    int rows() const { return 2; }
    int own() const { return 3; }
    Named name;
  };

  template<typename T>
  int List<T>::twice(int n) const { return n + 20; }

  // A class derived from it: collect overrides List's in every instance, twice what List's overrides in some.
  template<typename T>
  class Sorted : public List<T>
  {
  public:
    int collect(int n) const { return n + 40; }
    int twice(int n) const { return n + 50; }
  };
}

// Every instance's base has the function.
template<typename B>
class Always : public B
{
public:
  int collect(int n) const { return n + 60; }
};

// No instance's has.
template<typename B>
class Never : public B
{
public:
  int collect(int n) const { return n + 70; }
};

// A class in a class template.
template<typename B>
class Owner
{
public:
  class Part : public B
  {
  public:
    int collect(int n) const { return n + 80; }
  };
};

int collected(const gc::Collector& c) { return c.collect(1) * 10000 + c.twice(1) * 100 + c(1); }
int named(const Named& n) { return n.collect(1); }
int rows(const Row& r) { return r.rows(); }

int main()
{
  views::List<int> ofCollector;
  views::List<short> ofNamed;
  views::List<char> ofPlain;
  if (collected(ofCollector) != 112131 || named(ofNamed) != 11 || ofPlain.collect(1) != 11 || ofPlain.twice(1) != 21 || ofPlain(1) != 31)
    return 1;
  if (rows(ofCollector) != 2 || rows(ofPlain) != 2 || ofNamed.own() != 3)
    return 2;
  views::Sorted<int> sorted;
  views::Sorted<char> plainSorted;
  const views::List<char>& list = plainSorted;
  if (collected(sorted) != 415131 || list.collect(1) != 41 || list.twice(1) != 21 || plainSorted.twice(1) != 51)
    return 3;
  Always<gc::Collector> always;
  Always<Named> alwaysNamed;
  Never<Plain> never;
  if (collected(always) != 610203 || named(alwaysNamed) != 61 || never.collect(1) != 71)
    return 4;
  Owner<Named>::Part part;
  Owner<Plain>::Part plainPart;
  if (named(part) != 81 || plainPart.collect(1) != 81)
    return 5;
  return 0;
}
