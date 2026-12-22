// cppinput: a member specialized for an instance, whose names are both its base's and the global namespace's
// The code of `template<> int Composed<float>::of(Id id) {...}` is no template's: from the member's name on, its parameters,
// trailing result type and body, or a static member's value, a name is the instance's base's (Base<float>::Id) before the
// global namespace's. What stands before the member's name, a leading result type and the arguments of the class
// (`Composed<Id>::`), is looked up outside the class, where C++ and kpp find the global one ([basic.lookup.unqual] 8).
template<typename T> struct Base
{
  using Id = T;
  struct Row { int a = 1; };
  static constexpr int limit = 5;
  template<typename U> struct Of { U first{}; U second{}; };
  enum Kind { Small = 7, Large = 9 };
};
struct Row { int a[3] = {1, 2, 3}; };
using Id = char;
enum Kind { Small = 70, Large = 90 };
constexpr int limit = 50;
template<typename U> struct Of { U only{}; };

template<typename T> struct Composed : Base<T>
{
  int kind() const { return 0; }
  ::Row row() const { return {}; }
  typename Base<T>::Row own() const { return {}; }
  static int of(typename Base<T>::Id) { return 0; }
  ::Kind global() const { return ::Small; }
  typename Base<T>::Kind mine() const { return Base<T>::Small; }
  int sum(const Of<T>&, typename Base<T>::template Of<T>*) const { return 0; }
  static int count;
  int array[3] = {1, 2, 3};
};
template<> Row Composed<float>::row() const { return ::Row{}; }
template<> auto Composed<float>::own() const -> Row { return Row{}; }
template<> int Composed<float>::of(Id id) { return sizeof(Id) * 10 + sizeof(id); }
template<> int Composed<Id>::kind() const { return sizeof(Id) + limit * 10; }
template<> Kind Composed<float>::global() const { return ::Large; }
template<> auto Composed<float>::mine() const -> Kind { return Large; }
template<> int Composed<float>::sum(const ::Of<float>& a, Of<float>* b) const { return sizeof(a) + 10 * sizeof(*b); }
template<> int Composed<float>::count = limit + Large;
template<> int Composed<double>::count = sizeof(Of<char>);

int main()
{
  Composed<float> f;
  Composed<char> c;
  if (f.row().a[2] != 3 || f.own().a != 1)
    return 1;
  if (Composed<float>::of(1.5f) != 44)
    return 2;
  if (c.kind() != 51)
    return 3;
  if (f.global() != 90 || f.mine() != 9)
    return 4;
  Base<float>::Of<float> two;
  if (f.sum(Of<float>{}, &two) != 84)
    return 5;
  if (Composed<float>::count != 14 || Composed<double>::count != 2)
    return 6;
  return 0;
}
