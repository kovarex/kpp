// cppinput: a statement that begins with `typename T::Ref` and a parenthesis is an expression where the parentheses
// hold no declarator, as ceres's `typename EigenTypes<kRowBlockSize>::VectorRef(sj.data(), row.block.size) = ...;`
// (until 2026-12-22 a declaration, a parse error), and a declaration of the name in them otherwise, as C++ reads it.
#include <cstdio>

template <int N>
struct Types
{
  struct Ref
  {
    int* at = nullptr;
    int n = 0;

    Ref() {}
    Ref(int* first, int count) : at(first), n(count) {}
    Ref& operator=(const Ref& other)
    {
      for (int i = 0; i < n; ++i)
        at[i] = other.at[i];
      return *this;
    }
  };
};

struct Holder
{
  int values[3] = {1, 2, 3};
  int size = 3;
  int* data() { return values; }
};

template <int N>
void copy(Holder& to, Holder& from)
{
  typename Types<N>::Ref(to.data(), to.size) =
      typename Types<N>::Ref(from.data(), from.size);
  typename Types<N>::Ref(named);
  named.at = to.data() + 1;
  named.at[0] += 10;
}

int main()
{
  Holder a, b;
  b.values[0] = 7;
  b.values[2] = 9;
  copy<2>(a, b);
  printf("%d %d %d\n", a.values[0], a.values[1], a.values[2]);
  return a.values[1] == 12 ? 0 : 1;
}
