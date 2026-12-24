// A macro that is a namespace's name is its one name in every file, whose functions are the ones their header declares: also in a
// source file that includes, after the macro's header, one that includes it again under a condition (OpenColorIO's SSE.h, `#if
// OCIO_USE_SSE2`). cornersOf is not this file's own there, and main.cpp calls it.
#include "api.h"
#include "lanes.h"
namespace LIB_NAMESPACE
{
int cornersOf(const Shape& shape) { return lanes(shape) + 1; }
}
