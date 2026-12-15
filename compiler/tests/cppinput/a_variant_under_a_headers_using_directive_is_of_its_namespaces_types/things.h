// Two namespaces with a Thing each, and two that see one of them through a using-directive written here.
#pragma once

namespace outer {
namespace b {
struct Thing {
  int v = 7;
};
}  // namespace b

namespace c {
struct Thing {
  int v = 8;
};
}  // namespace c

namespace a {
using namespace b;
}  // namespace a

namespace d {
using namespace c;
}  // namespace d
}  // namespace outer
