#ifndef LANES_H
#define LANES_H
#include "config.h"
#if LIB_USE_LANES
#include "api.h"
namespace LIB_NAMESPACE
{
inline int lanes(const Shape& shape) { return shape.sides * 4; }
}
#endif
#endif
