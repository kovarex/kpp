// cppinput: std::is_aggregate_v, which Unreal's Core asks in IsImplicitlyConstructible.h, converts to the library's std::isAggregate,
// where it was written without std:: and was undeclared
#include <type_traits>

struct FTwoFieldAggregate
{
  void* Ptr;
  bool bFlag;
};

struct FTwoArgConstructor
{
  FTwoArgConstructor(void*, bool);
};

template <typename T, typename... ArgTypes>
constexpr bool OnlyEmptyList = !std::is_aggregate_v<T> || sizeof...(ArgTypes) == 0;

int main()
{
  return OnlyEmptyList<FTwoFieldAggregate> && !OnlyEmptyList<FTwoFieldAggregate, void*> && OnlyEmptyList<FTwoArgConstructor, void*, bool> ? 0 : 1;
}
