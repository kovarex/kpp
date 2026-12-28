// cppinput: std::conjunction, disjunction and negation in the text of a macro, which the converter writes at its use, are the library's classes where a member of them is named, an object of them is made, a class derives from them or a trait takes them, and its variables where C++ has the _v (abseil's any_invocable.h)
#include <cstdio>
#include <type_traits>

template<typename T>
struct AlwaysTrue : std::true_type {};

#define CONSTRAINT_true(quals) \
  std::enable_if_t<std::disjunction<std::is_nothrow_invocable_r<R, F quals>, \
                                    std::conjunction<std::is_nothrow_invocable<F quals>, std::is_same<R, std::invoke_result_t<F quals>>>>::value>
#define CONSTRAINT_false(quals)

#define DECLARE_IMPL(NAME, quals, noex) \
  template<typename R> struct NAME \
  { \
    template<typename F> static constexpr bool both = std::conjunction_v<std::is_invocable<F quals>, std::negation<std::is_same<R, F>>>; \
    template<typename F, typename = CONSTRAINT_##noex(quals)> static int call(F quals f) { return int(f()) + (both<F> ? 100 : 0); } \
    static int call(...) { return -1; } \
  }

DECLARE_IMPL(Plain, &, true);
DECLARE_IMPL(Constant, const&, true);

#define DECLARE_BOTH(NAME, A, B) \
  template<typename T> struct NAME : public std::conjunction<std::is_same<T, A>, std::is_same<T, B>> {}
DECLARE_BOTH(Both, int, int);

#define HAS_VALUE(...) std::is_base_of_v<std::true_type, std::disjunction<__VA_ARGS__>>
#define ANSWER(T) answer(std::negation<std::is_same<T, int>>{})
int answer(std::true_type) { return 1; }
int answer(std::false_type) { return 0; }

int throwing() { return 5; }
int silent() noexcept { return 7; }

int main()
{
  printf("%d %d %d\n", Plain<int>::call(silent), Plain<int>::call(throwing), Constant<int>::call([]() noexcept { return 'a'; }));
  printf("%d\n", int(AlwaysTrue<std::enable_if_t<std::negation<std::is_same<int, char>>::value>>::value));
  printf("%d %d %d %d\n", int(Both<int>::value), int(HAS_VALUE(std::is_signed<int>, std::is_pointer<int>)), ANSWER(int), ANSWER(char));
  return 0;
}
