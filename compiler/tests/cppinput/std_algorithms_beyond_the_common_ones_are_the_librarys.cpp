// <algorithm>'s and <numeric>'s less common functions (abseil's, ceres's), in the library's spelling: std::partialSum, ...
#include <algorithm>
#include <numeric>
#include <vector>
#include <random>

int main()
{
  std::vector<int> a = {1, 2, 3, 4}, b(4), c(4);
  std::partial_sum(a.begin(), a.end(), b.begin());
  if (b[3] != 10) return 1;
  std::adjacent_difference(b.begin(), b.end(), c.begin());
  if (c[3] != 4) return 2;
  std::vector<int> d = {1, 2, 9, 4};
  if (*std::mismatch(a.begin(), a.end(), d.begin()).first != 3) return 3;
  if (!std::includes(a.begin(), a.end(), b.begin(), b.begin() + 1)) return 4;
  std::vector<int> e(4);
  std::reverse_copy(a.begin(), a.end(), e.begin());
  if (e[0] != 4) return 5;
  if (!std::is_permutation(a.begin(), a.end(), e.begin())) return 6;
  auto mm = std::minmax_element(d.begin(), d.end());
  if (*mm.second != 9) return 7;
  std::vector<int> f;
  std::unique_copy(a.begin(), a.end(), std::back_inserter(f));
  if (f.size() != 4) return 8;
  if (std::search_n(a.begin(), a.end(), 1, 3) == a.end()) return 9;
  return 0;
}
