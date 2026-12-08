#ifndef PATH_H
#define PATH_H

#include "config.h"

#ifdef FAST_PATH
inline int pathCost() { return 1; }
#else
inline int pathCost() { return 2; }
#endif

#endif
