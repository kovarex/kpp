// hash's specialization names numeric_limits bare, which only another file of the program specializes.
#include <functional>
#include <limits>
#include <stddef.h>
#include "half.h"
struct Key { int bits; };
namespace std
{
template <> struct hash<Key>
{
  size_t operator()(const Key& key) const { return size_t(key.bits % numeric_limits<signed char>::max()); }
};
}

int main() { return std::hash<Key>()(Key{130}) == 3 && std::numeric_limits<Half>::digits == 11 ? 0 : 1; }
