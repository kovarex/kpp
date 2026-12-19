// cppinput: std::is_nothrow_copy_constructible, std::is_nothrow_default_constructible and std::is_nothrow_copy_assignable,
// as classes (`::value`) and as _v variables, convert to the library's isNothrowCopyConstructible,
// isNothrowDefaultConstructible and isNothrowCopyAssignable, where they lost their std:: and were undeclared (TBB's
// raii_guard, whose static_assert was "a condition the compiler cannot evaluate yet" in kpp's check of Blender)
#include <type_traits>

template <typename Func>
class raii_guard
{
public:
  static_assert(std::is_nothrow_copy_constructible<Func>::value && std::is_nothrow_move_constructible<Func>::value,
                "Throwing an exception during the Func copy or move construction cause an unexpected behavior.");
  raii_guard(Func f) noexcept : my_func(f) {}
  Func my_func;
};

struct Quiet
{
  int operator()() const { return 0; }
};

struct Loud
{
  Loud() {}
  Loud(const Loud&) {}
  Loud& operator=(const Loud&) { return *this; }
};

int main()
{
  static_assert(std::is_nothrow_default_constructible_v<Quiet> && !std::is_nothrow_default_constructible<Loud>::value);
  static_assert(std::is_nothrow_copy_assignable<Quiet>::value && !std::is_nothrow_copy_assignable_v<Loud>);
  static_assert(std::is_nothrow_copy_constructible_v<Quiet> && !std::is_nothrow_copy_constructible<Loud>::value);
  raii_guard<Quiet> guard(Quiet{});
  return guard.my_func();
}
