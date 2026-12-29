#pragma once
inline unsigned typeHash(unsigned long long value) { return unsigned(value % 1000) + 1000; }
inline unsigned weigh(unsigned long long value) { return unsigned(value % 1000) + 2000; }
namespace lib
{
  inline unsigned rate(unsigned long long value) { return unsigned(value % 1000) + 3000; }
}
