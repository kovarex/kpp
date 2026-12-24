#pragma once
#include <algorithm>
#include <iterator>
#include "list.h"

namespace shapes
{
struct Region;
}

// Both directives in a header, as ThorVG's tvgCommon.h has them: its sources define the members of shapes' classes
// at the global namespace, which C++ finds through the second.
using namespace std;
using namespace shapes;
