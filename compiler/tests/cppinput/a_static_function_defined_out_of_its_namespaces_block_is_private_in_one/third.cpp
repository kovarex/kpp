#include "util.h"
int outer::widthOf(int value) { return value + 50; }
namespace outer { namespace inner { int widthHere() { return widthOf(2); } } }
int fromThird() { return outer::inner::widthHere(); }
