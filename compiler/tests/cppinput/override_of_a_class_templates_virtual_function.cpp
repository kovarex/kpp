// A class derived from an instance of a class template overrides the template's virtual functions, whose
// parameters are written with the template's parameters: re2's walkers (`class Compiler : public
// Regexp::Walker<Frag>`, a class template declared in its class and defined after it, with `virtual T
// PreVisit(Regexp* re, T parent_arg, bool* stop)`, PostVisit with a `T* child_args`, ShortVisit and Copy),
// which C++ lets leave out `override`. The conversion writes it where the parameter types are the base's with
// the base's arguments in place of the template's parameters: a struct, int, a typedef of int, a pointer (`T*`
// is `Expression**`), and two parameters. A function of the same name whose parameters differ overrides
// nothing and gets no `override`.
#include <stdio.h>

class Expression
{
public:
  Expression(int value, Expression* left) : value(value), left(left) {}

  template<typename T> class Walker;

  int value;
  Expression* left;
};

template<typename T> class Expression::Walker
{
public:
  virtual ~Walker() {}

  virtual T Visit(Expression* e, T parent) = 0;
  virtual T Combine(Expression* e, T parent, T* children, int count) { return children[count - 1]; }
  virtual T Copy(T arg) { return arg; }

  T Walk(Expression* e, T top)
  {
    T children[2] = {Visit(e, top), Copy(top)};
    return Combine(e, top, children, 2);
  }
};

struct Frag
{
  int begin;
  int end;
};

class Compiler : public Expression::Walker<Frag>
{
public:
  Frag Visit(Expression* e, Frag parent)
  {
    Frag f;
    f.begin = parent.begin + e->value;
    f.end = parent.end;
    return f;
  }

  Frag Combine(Expression*, Frag, Frag* children, int count)
  {
    Frag f;
    f.begin = children[0].begin * 10 + count;
    f.end = children[1].end;
    return f;
  }

  Frag Copy(Frag arg)
  {
    arg.end += 100;
    return arg;
  }
};

class Counter : public Expression::Walker<int>
{
public:
  virtual int Visit(Expression* e, int parent) { return parent + e->value; }
  int Copy(int arg, int extra) { return arg + extra; }
};

typedef int Ignored;

class Checker : public Expression::Walker<Ignored>
{
public:
  virtual Ignored Visit(Expression* e, Ignored ignored) { return e->value == 7 ? ignored : -1; }
  virtual Ignored Copy(Ignored) { return 3; }
};

class Rewriter : public Expression::Walker<Expression*>
{
public:
  Expression* Visit(Expression* e, Expression*) { return e->left; }
  Expression* Combine(Expression*, Expression* parent, Expression** children, int count) { return count == 2 ? children[0] : parent; }
};

template<typename K, typename V> class Table
{
public:
  virtual ~Table() {}

  virtual V Get(K key) const = 0;
  virtual void Put(K key, V value) = 0;
};

class Names : public Table<int, const char*>
{
public:
  const char* Get(int key) const { return key == 1 ? first : "none"; }
  void Put(int key, const char* value)
  {
    if (key == 1)
      first = value;
  }

private:
  const char* first = "unset";
};

int main()
{
  Expression inner(5, nullptr);
  Expression outer(7, &inner);
  Compiler compiler;
  Expression::Walker<Frag>* walker = &compiler;
  Frag top;
  top.begin = 1;
  top.end = 2;
  Frag f = walker->Walk(&outer, top);
  if (f.begin != 82 || f.end != 102)
    return 1;
  Counter counter;
  if (counter.Walk(&outer, 3) != 3 || counter.Visit(&inner, 1) != 6 || counter.Copy(1, 2) != 3)
    return 2;
  Checker checker;
  if (checker.Walk(&outer, 4) != 3)
    return 3;
  Rewriter rewriter;
  if (rewriter.Walk(&outer, &outer) != &inner)
    return 4;
  Names names;
  Table<int, const char*>* table = &names;
  table->Put(1, "first");
  if (table->Get(1)[0] != 'f' || table->Get(2)[0] != 'n')
    return 5;
  printf("ok\n");
  return 0;
}
