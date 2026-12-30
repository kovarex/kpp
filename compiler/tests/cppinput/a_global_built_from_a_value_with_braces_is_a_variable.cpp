// An argument that is a value with braces, after names or before them, makes the list an object's initializer: no
// parameter has braces but in its default value, after its `=`.
extern "C" int printf(const char*, ...);

struct Arg
{
  int v = 1;
};

struct Sum
{
  int v;
  Sum(Arg a, Arg b) : v(a.v + b.v) {}
  static Sum shared;
};

template<typename T, int N>
struct Row
{
  T v = N;
};

Arg first;
Sum after(first, Arg{});
Sum before(Arg{}, first);
Sum Sum::shared(first, Arg{4});
int withDefault(Arg a, Arg b = Arg{5}, Row<int, 3> row = Row<int, 3>{});

int withDefault(Arg a, Arg b, Row<int, 3> row)
{
  return a.v + b.v + row.v;
}

int main()
{
  printf("%d %d %d %d\n", after.v, before.v, Sum::shared.v, withDefault(first));
  return 0;
}
