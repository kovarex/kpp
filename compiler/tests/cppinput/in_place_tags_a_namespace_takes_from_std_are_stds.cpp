// The in-place tags a library's namespace takes from std by using-declarations in a header (abseil's absl/utility.h),
// named through that namespace in the file that includes it: std's tags and their values.
#include "in_place_tags_a_namespace_takes_from_std_are_stds.h"

struct Box {
  int value = 0;
  template <class T>
  Box(lib::in_place_type_t<T>, int v) : value(v + int(sizeof(T))) {}
  Box(lib::in_place_t, int v) : value(-v) {}
};

int main() {
  Box typed(lib::in_place_type<long long>, 2);
  Box plain(lib::in_place, 5);
  return typed.value == 10 && plain.value == -5 ? 0 : 1;
}
