// `Buf Algo::abs(const Buf& a) {...}` in the block of the namespace around Algo is Algo's function, and its parameters and
// body see Algo's names before those around the definition ([basic.lookup.unqual]). OpenImageIO's
// imagebufalgo_pixelmath.cpp defines its functions so, and `ImageBufAlgo::abs(const ImageBuf& A, ...)` calls `abs(result,
// A, roi, nthreads)`: until 2026-12-22 that was std::abs, as pow was std::pow, and a name that a removed using-directive
// finds too was written as that one's, silently (extent here, Other's).
#include "algo.h"
#include "others.h"

using namespace Other;

namespace Lib { inline namespace v1 {
bool Algo::abs(Buf& dst, const Buf& a, int threads)
{
  dst.v = std::abs(a.v);
  return threads == 0;
}

Buf Algo::abs(const Buf& a, int threads)
{
  Buf result;
  bool ok = abs(result, a, threads);
  if (!ok)
    result.v = 0;
  return result;
}

bool Algo::pow(Buf& dst, const Buf& a, float b)
{
  dst.v = std::pow(a.v, b);
  return true;
}

Buf Algo::pow(const Buf& a, float b)
{
  Buf result;
  pow(result, a, b);
  return result;
}

int Algo::spread(int n)
{
  return extent() * n + margin();
}

int outside()
{
  return extent();
}
} }

int main()
{
  Lib::Buf b;
  return Lib::Algo::abs(b).v == 2 && Lib::Algo::pow(b, 2).v == 4 && Lib::Algo::spread(2) == 17 && Lib::outside() == 70 && std::abs(-3) == 3 ? 0 : 1;
}
