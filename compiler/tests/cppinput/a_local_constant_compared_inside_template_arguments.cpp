// cppinput: a `<` after a constant that the function around it declares compares, as one after a constant parameter of a
// template does, also where the template arguments around it could be the constant's own (a helper class that calls itself
// with the next index while there is one, as in Unreal's Chaos), and no `>>` after it is taken for a shift
#include <type_traits>
template<int At, int Count, typename T> struct Helper
{
  static int sum(T v)
  {
    constexpr int Next = At + 1;
    if (Next < Count)
    {
      return v + Helper<Next < Count ? Next : 0, Count, T>::sum(v);
    }
    return v;
  }
  template<typename V> static int sum2(T v, V w)
  {
    const int Next = At + 1;
    if (Next < Count)
    {
      return v + w + Helper < Next < Count ? Next : 0, Count, T>::sum2(v, w);
    }
    return v;
  }
};
template<int N> struct Number { static constexpr int value = N; };
int chosen(int count)
{
  constexpr int Size = 3;
  using Chosen = std::conditional_t<Size < 3, Number<1>, std::conditional_t<Size < 4, Number<2>, Number<3>>>;
  int shifted = Size < count >> 1 ? 10 : 20;
  return Chosen::value + shifted;
}
template<typename T> int Next(T v) { return int(sizeof(v)); }
int main()
{
  return Helper<0, 4, int>::sum(5) == 20 && Helper<1, 4, int>::sum2(5, 1L) == 17 && chosen(8) == 12 && chosen(6) == 22 && Next<char>(3) == 1 ? 0 : 1;
}
