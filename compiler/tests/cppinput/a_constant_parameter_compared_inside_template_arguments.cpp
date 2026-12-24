// cppinput: a `<` after a constant parameter of a template compares, also where the template arguments around it could be the
// parameter's own, `std::conditional_t<Index < 0, Argument<void>, std::conditional_t<...>>` (Unreal's
// TypedElementQueryFunctionArguments.h); a member template named like one of another object takes its arguments
#include <cstdint>
#include <type_traits>
template<typename T> struct Argument { using Type = T; };
template<int Index, typename... Args> struct InfoImpl {};
template<int Index, typename Front, typename... Args>
struct InfoImpl<Index, Front, Args...>
{
  using Type =
    std::conditional_t<Index < 0, Argument<void>,
      std::conditional_t<Index == 0, Argument<Front>,
        typename InfoImpl<Index - 1, Args...>::Type>>;
};
template<int Index> struct InfoImpl<Index> { using Type = Argument<void>; };
static_assert(std::is_same_v<InfoImpl<1, int, bool, char>::Type, Argument<bool>>);
static_assert(std::is_same_v<InfoImpl<-1, int>::Type, Argument<void>>);
static_assert(std::is_same_v<InfoImpl<4, int>::Type, Argument<void>>);
struct Source { template<int K> int count() const { return K * 2; } };
template<short count, typename = std::enable_if_t<count < 10, Argument<int>>>
int take(const Source& source, const Source* other)
{
  int size = count < 5 ? 1 : 2;
  bool both = count < 5, more = size > (1);
  return source.count<count>() + other->count<3>() + size * 100 + (both ? 1000 : 0) + (more ? 5000 : 0);
}
template<uint32_t Size> struct Buffer
{
  template<unsigned Other> static constexpr bool fits = Size < Other;
  using Wide = std::conditional_t<Size < 4, std::integral_constant<int, 1>, std::conditional_t<Size < 8, std::integral_constant<int, 2>, std::integral_constant<int, 3>>>;
};
int main()
{
  Source source;
  return take<4>(source, &source) == 8 + 6 + 100 + 1000 && take<7>(source, &source) == 14 + 6 + 200 + 5000 && Buffer<3>::fits<4> &&
             !Buffer<4>::fits<4> && Buffer<3>::Wide::value == 1 && Buffer<7>::Wide::value == 2 && Buffer<9>::Wide::value == 3 ? 0 : 1;
}
