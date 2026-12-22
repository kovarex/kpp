#pragma once
#include <cmath>
#include <cstdlib>

namespace Lib { inline namespace v1 {
struct Buf
{
  float v = -2;
};
namespace Algo {
bool abs(Buf& dst, const Buf& a, int threads = 0);
Buf abs(const Buf& a, int threads = 0);
bool pow(Buf& dst, const Buf& a, float b);
Buf pow(const Buf& a, float b);
inline int extent() { return 5; }
int spread(int n);
}
int outside();
} }
