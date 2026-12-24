// cppinput: a template argument with `&&` or `||` at its top level is written in parentheses where kpp's grammar, which
// knows no template's name, reads a comparison (design.md 22): rtm's vector4f.h `static_condition<(comp0 == mix4::a || ...)
// && (...)>::test()`. Not where it reads the arguments: a type's, one beside an argument that can only be a type
enum class Mix { A, B, C, D, X, Y, Z, W };
namespace impl
{
  template<bool expression> struct Condition
  {
    static constexpr bool test() { return expression; }
    static constexpr int value = expression ? 1 : 2;
    enum Kind { Yes = expression ? 10 : 20 };
  };
  template<class T, bool expression, int by> struct Scaled
  {
    static constexpr int value = (expression ? 100 : 200) * by;
  };
}
template<bool B, class T> struct EnableIf { using Type = T; };
template<class T> constexpr bool small = sizeof(T) < 4;

template<Mix c0, Mix c1, Mix c2, Mix c3>
int mix()
{
  if (impl::Condition<(c0 == Mix::A || c0 == Mix::X) && (c1 == Mix::B || c1 == Mix::Y) &&
                      (c2 == Mix::C || c2 == Mix::Z) && (c3 == Mix::D || c3 == Mix::W)>::test())
    return 1;
  if (impl::Condition<c0 == Mix::X && c1 == Mix::Y>::test() && c2 == Mix::A)
    return 2;
  return impl::Condition<small<char> || small<long>>::value + impl::Condition<c0 == Mix::B || small<int>>::Yes;
}

int threshold = 5;

int main()
{
  int a = mix<Mix::A, Mix::Y, Mix::C, Mix::W>(), b = mix<Mix::X, Mix::Y, Mix::A, Mix::W>(), c = mix<Mix::B, Mix::Y, Mix::A, Mix::W>();
  typename EnableIf<small<char> && small<short>, int>::Type d = impl::Scaled<int*, small<char> && small<long>, 3>::value;
  int e = impl::Scaled<Mix, small<char> && !small<long>, 1 + 1>::value;
  bool compared = a < b && b > ::threshold;
  return a == 1 && b == 2 && c == 11 && d == 600 && e == 200 && !compared ? 0 : 1;
}
