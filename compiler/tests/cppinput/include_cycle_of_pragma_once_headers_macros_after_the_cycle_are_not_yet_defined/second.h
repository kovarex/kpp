#pragma once
#include "first.h"
#ifdef SECOND_DONE
inline int secondMode() { return 4; }
#else
inline int secondMode() { return 3; }
#endif
#define SECOND_DONE 1
