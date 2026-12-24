#include "lengths.h"
namespace outer
{
// The global one: no file that this one reads declares outer's or inner's.
int calls() { return matchOf(1); }
template <class T> int called(const T& value) { return matchOf(value); }
int dependent() { return called(2); }
}
