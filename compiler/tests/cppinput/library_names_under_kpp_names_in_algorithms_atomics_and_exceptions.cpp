// The library's std::atomic_ref, std::set_union, std::set_symmetric_difference, std::find_first_of, std::partial_sort,
// std::partial_sort_copy, std::gcd and std::current_exception are written under kpp's names (std::AtomicRef,
// std::setUnion, ...). They lost their `std::`, a name kpp does not declare (Blender's clog.cc and Cycles' node.h
// `std::atomic_ref<int>(ref_count).fetch_add(1)`, GHOST's `std::find_first_of`, oneTBB's `std::current_exception()`:
// about 50 errors of kpp's check of Blender's conversion).
#include <algorithm>
#include <atomic>
#include <exception>
#include <iterator>
#include <numeric>
#include <vector>

int main()
{
  int counter = 1;
  std::atomic_ref<int>(counter).fetch_add(2);
  const std::vector<int> a{1, 2, 3, 5};
  const std::vector<int> b{2, 3, 4};
  std::vector<int> either;
  std::vector<int> one;
  std::set_union(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(either));
  std::set_symmetric_difference(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(one));
  const auto first = std::find_first_of(a.begin(), a.end(), b.begin(), b.end());
  std::vector<int> order{5, 1, 4, 2, 3};
  std::partial_sort(order.begin(), order.begin() + 2, order.end());
  std::vector<int> smallest(2);
  std::partial_sort_copy(a.begin(), a.end(), smallest.begin(), smallest.end());
  const std::exception_ptr none = std::current_exception();
  const bool sets = either.size() == 5 && one.size() == 3 && *first == 2;
  const bool sorted = order[0] == 1 && order[1] == 2 && smallest[1] == 2;
  return counter == 3 && sets && sorted && std::gcd(12, 18) == 6 && none == nullptr ? 0 : 1;
}
