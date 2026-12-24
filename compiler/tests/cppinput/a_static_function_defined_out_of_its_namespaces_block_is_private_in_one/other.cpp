#include "util.h"
namespace util { static int pick(int value); }
static int util::pick(int value) { return value + 1000; }
namespace outer { namespace inner { int widthOf(int value); } }
int outer::inner::widthOf(int value) { return value * 7; }
int fromOther() { return util::pick(outer::inner::widthOf(1)); }
