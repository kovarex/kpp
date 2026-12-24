#include "lib.h"
namespace lib
{
namespace inner
{
// No header declares these: in C++ only this file finds them.
int bitsNeeded(int value) { return value ? 32 : 31; }
int bitsNeeded(long long value) { return value ? 64 : 63; }
int widthOf(int value);
int vectorBits() { return bitsNeeded(1) + bitsNeeded(2LL) + widthOf(1); }
int widthOf(const int value) { return value + 100; }
template <class T> int lanesOf(T) { return 1; }
template <> int lanesOf(double) { return 2; }
int onlyHere(int value) { return value + 1; } // no other file spells it
}
int vectors() { return inner::vectorBits() + inner::lanesOf(1) + inner::lanesOf(1.5) + inner::onlyHere(1); }
}
