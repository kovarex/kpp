#include "cache.h"
#include "helpers.h"
#include <vector>

int pick(std::true_type) { return 1; }
int pick(std::false_type) { return 0; }

int main()
{
    auto cache = toml::make_cache([](int x) { return x * 3; });
    toml::plain p = 4;
    std::vector<int> v = {1, 2, 3};
    int a = pick(tbb::detail::disjunction<std::is_same<int, int>, std::is_same<int, float>>());
    int b = pick(tbb::detail::conjunction<std::is_same<int, int>, std::is_same<int, float>>());
    bool c = toml::both_numbers<int, double> && !toml::both_numbers<bool, int> && toml::is_number<double>::value && !toml::is_number<float>::value;
    return cache.get() == 6 && p == 4 && a == 1 && b == 0 && c && Eigen::internal::index_list_size(v) == 3 ? 0 : 1;
}
