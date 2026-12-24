#include "text.h"
#include "others.h"
static_assert(base::lib::Parted<base::wide::Four<int>>);
namespace base { int others() { return lib::lengthOf(1) + lib::depthOf(1) + widthOf(1); } }
int others() { return base::others(); }
