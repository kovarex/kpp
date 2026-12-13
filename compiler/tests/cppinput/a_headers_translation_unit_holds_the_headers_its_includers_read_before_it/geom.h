// Freestyle's geometry/Geom.h: it includes precision.h, and its users read std's names bare.
#pragma once
#include <iterator>
#include <vector>
#include "precision.h"

using namespace std;

namespace geo
{
inline distance twice(distance x) { return 2 * x; }
}
