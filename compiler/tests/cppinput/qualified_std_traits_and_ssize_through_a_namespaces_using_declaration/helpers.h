#pragma once
#include <type_traits>
#include <iterator>
#include <utility>

namespace tbb { namespace detail { inline namespace d0 {
using std::conjunction;
using std::disjunction;
} } }

namespace Eigen { namespace internal {
template<typename T>
auto index_list_size(T&& x)
{
    using std::ssize;
    return ssize(std::forward<T>(x));
}
} }
