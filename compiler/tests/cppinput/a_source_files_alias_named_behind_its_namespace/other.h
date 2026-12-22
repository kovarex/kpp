#pragma once
#include "values.h"
namespace game::tone
{
using Permutation = Pair<int, 40>;
inline int permuted() { return Permutation().count; }
}
