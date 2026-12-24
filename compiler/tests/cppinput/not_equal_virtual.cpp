// cppinput: a virtual operator!= (Freestyle's iterators and winged edges) goes as a plain one does where its class has
// its == and no class derived from it, in any converted file, overrides an == or !=: made the == where the == is
// written through it, dropped where it is the =='s negation term by term. Where a derived class overrides one, only an
// != returning its object's == negated (`return !(*this == it);`, which the call dispatches as kpp's !(a == b) does)
// is dropped: Interface0DIteratorNested beside its pure virtual ==, which the iterators derived from it override
class Point
{
public:
  explicit Point(int index) : index(index) {}
  int index;
};

class PointIterator
{
public:
  PointIterator(Point* a, Point* b, float t) : A(a), B(b), T(t) {}
  virtual ~PointIterator() {}

  virtual bool operator!=(const PointIterator& b) const { return ((A != b.A) || (B != b.B) || (T != b.T)); }
  virtual bool operator==(const PointIterator& b) const { return !(*this != b); }

private:
  Point* A;
  Point* B;
  float T;
};

class EdgeIterator
{
public:
  explicit EdgeIterator(Point* current) : current(current) {}
  virtual ~EdgeIterator() {}

  virtual bool operator!=(const EdgeIterator& b) const { return ((current) != (b.current)); }
  virtual bool operator==(const EdgeIterator& b) const { return ((current) == (b.current)); }

private:
  Point* current;
};

class NestedIterator
{
public:
  virtual ~NestedIterator() {}
  virtual bool operator==(const NestedIterator& it) const = 0;
  virtual bool operator!=(const NestedIterator& it) const { return !(*this == it); }
};

class IndexIterator : public NestedIterator
{
public:
  explicit IndexIterator(int index) : index(index) {}

  bool operator==(const NestedIterator& it) const override
  {
    const IndexIterator* other = dynamic_cast<const IndexIterator*>(&it);
    return other && other->index == index;
  }

private:
  int index;
};

int main()
{
  Point p(1), q(2);
  PointIterator a(&p, &q, 0.5f), b(&p, &q, 0.5f), c(&p, &p, 0.5f);
  const PointIterator& ra = a;
  if (ra != b || !(a != c) || !(a == b) || a == c)
    return 1;
  EdgeIterator e(&p), f(&p), g(&q);
  if (e != f || !(e != g) || !(e == f) || e == g)
    return 2;
  IndexIterator i(1), j(1), k(2);
  const NestedIterator& ri = i;
  if (ri != j || !(ri != k) || !(ri == j) || ri == k)
    return 3;
  return 0;
}
