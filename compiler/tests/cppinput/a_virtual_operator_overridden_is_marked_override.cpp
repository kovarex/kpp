// cppinput: an operator of a derived class that overrides a base's virtual operator is marked override, as its other
// functions are: Blender's freestyle UnaryFunction0D<T> declares `virtual int operator()(Interface0DIterator &iter)`,
// and each function class derived from it its own `int operator()(Interface0DIterator &iter);` ("this operator
// overrides a virtual function", 79 errors of kpp's check of Blender's conversion); its iterators' `operator*` and
// `operator++` are virtual too.
template<typename T> struct Function
{
  virtual ~Function() {}
  virtual int operator()(T& value)
  {
    value = 0;
    return 1;
  }
};

struct Twice : Function<int>
{
  int operator()(int& value)
  {
    value *= 2;
    return 0;
  }
};

struct Cursor
{
  int at = 0;
  virtual ~Cursor() {}
  virtual int operator*() const { return at; }
  virtual Cursor& operator++()
  {
    ++at;
    return *this;
  }
  virtual int operator[](int i) const { return at + i; }
};

struct EvenCursor : Cursor
{
  int operator*() const { return at * 2; }
  Cursor& operator++()
  {
    at += 2;
    return *this;
  }
  int operator[](int i) const { return at * 2 + i; }
};

int main()
{
  Twice twice;
  Function<int>& function = twice;
  int value = 21;
  int status = function(value);
  EvenCursor even;
  Cursor& cursor = even;
  ++cursor;
  return status == 0 && value == 42 && *cursor == 4 && cursor[1] == 5 ? 0 : 1;
}
