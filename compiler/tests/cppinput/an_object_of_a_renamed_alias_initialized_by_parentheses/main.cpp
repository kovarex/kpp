#include "counter.h"
using FCounter = Traces::FCounter;
template<class T> using THeld = Holder<T>;
FCounter first("first", 3);
const FCounter second("second", 4);
THeld<FCounter> held(&first, 5);
FCounter* fourth = new FCounter("fourth", 6);
long other();
int main()
{
  FCounter local("local", 7);
  return first.value + second.value + held.extra + held.held->value + fourth->value + local.value + other() == 28 + 9 ? 0 : 1;
}
