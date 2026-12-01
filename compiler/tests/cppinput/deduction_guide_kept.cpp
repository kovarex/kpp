// cppinput: a deduction guide stays, as kpp deduces a class's arguments by its guides as C++ does: `Text t("hi")` is a
// Text<std::string> by its guide where its constructor alone deduces a Text<const char*>, and a guide gives arguments no
// constructor deduces (`Range(v)` of a vector a Range<int>); they were removed, so the first was a Text<const char*>,
// silently, and the second deduced nothing (Unreal's TStringView(CharRangeType&&) -> TStringView<TElementType_T<...>>)
#include <string>
#include <type_traits>
#include <vector>

template <typename T>
struct Text
{
  Text(T v) : value(v) {}
  T value;
};

Text(const char*) -> Text<std::string>;

template <typename T>
struct Range
{
  template <typename R>
  Range(const R& r) : count(int(r.size())) {}
  int count;
};

template <typename R>
Range(const R&) -> Range<typename R::value_type>;

int main()
{
  Text t("hi");
  std::vector<int> v = {1, 2, 3};
  Range r(v);
  static_assert(std::is_same_v<decltype(t), Text<std::string>>);
  static_assert(std::is_same_v<decltype(r), Range<int>>);
  return int(t.value.size()) + r.count - 5;
}
