#include "span.h"
#include "sides.h"
#include "edge.h"
#include "mode.h"

#define LIMIT 5
static const Size limit(LIMIT);
#undef LIMIT

template<typename LIMIT> static LIMIT twice(LIMIT value) { return value * 2; }

int limits() { return twice(limit.value) + doubled(side()); }
