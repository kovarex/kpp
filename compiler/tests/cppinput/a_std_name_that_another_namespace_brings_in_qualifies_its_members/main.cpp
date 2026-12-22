// cppinput: a std name that a header's using-declaration brings into another namespace, qualified with that namespace
// and naming a member of the library's class: abseil's `using std::strong_ordering;` and its
// `absl::strong_ordering::less` are kpp's std::strong_ordering::less (until 2026-12-22 the type alone was converted,
// `absl::strong_ordering`, and one that went on left as written, a name nothing declares).
#include "order.h"

constexpr absl::weak_ordering order(int a)
{
  return a < 0 ? absl::weak_ordering::less : absl::weak_ordering::greater;
}

int main()
{
  absl::string s = "x";
  absl::Half one{1}, two{2};
  return absl::compare(one, two) == absl::strong_ordering::less && order(-1) == absl::weak_ordering::less && s.find('y') == absl::string::npos ? 0 : 1;
}
