// cppinput: the `T() = delete;` a class without a default constructor gets (a_class_without_a_default_constructor_has_it_deleted)
// names the class as the conversion writes it: Eigen's ReturnByValue.h defines `#define Unusable
// YOU_ARE_TRYING_TO_ACCESS_...` and then `class Unusable { Unusable(const Unusable&) {} ... };` in a class, so each use of
// the name is written as the macro's expansion; until 2026-12-21 the deleted line kept the macro's name, `Unusable() =
// delete;`, beside a class of another name (Blender's Eigen: "expected a member", ReturnByValue.kpp:74).
#include <cstdio>
#include <type_traits>

struct Holder
{
#define Unusable YOU_ARE_TRYING_TO_ACCESS_A_COEFFICIENT_THAT_IS_NOT_THERE
  class Unusable
  {
  public:
    Unusable(const Unusable&) {}
    Unusable& operator=(const Unusable&) { return *this; }
  };
  const Unusable* coefficient() const { return nullptr; }
  static constexpr bool constructible = std::is_default_constructible<Unusable>::value;
#undef Unusable
  int value = 2;
};

int main()
{
  Holder holder;
  printf("%d %d %d\n", holder.value, holder.coefficient() == nullptr ? 1 : 0, Holder::constructible ? 1 : 0);
  return 0;
}
