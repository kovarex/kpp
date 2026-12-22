#pragma once
#include <compare>
#include <string>

namespace absl {
using std::strong_ordering;
using std::string;
using std::weak_ordering;

struct Half
{
  int v;
};

inline strong_ordering compare(const Half& a, const Half& b)
{
  return a.v < b.v ? strong_ordering::less : a.v > b.v ? absl::strong_ordering::greater : std::strong_ordering::equal;
}
}
