// cppinput: a header's using-declaration of a name that another namespace has by `using std::NAME;` names the library's,
// in the file, in those that include it and through further such declarations (acl's bit_cast.impl.h, `using
// rtm::rtm_impl::bit_cast;`, rtm's having `using std::bit_cast;`)
#pragma once
#include <bit>
#include <cstdint>
#include <memory>
#include <utility>

namespace low
{
  namespace low_impl
  {
    using std::bit_cast;
    using std::make_unique;
    using std::swap;
    struct Pair { int a, b; };
    inline void swap(Pair& x, Pair& y) { Pair t = x; x = y; y = t; x.a += 100; }
  }
  inline uint32_t bitsOf(float f) { return low_impl::bit_cast<uint32_t>(f); }
}
