#include "counter.h"
using FCounter = Counter<long>;
FCounter alone("alone", 9);
long other() { return alone.value; }
