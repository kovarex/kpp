#pragma once

/* Read otherwise where STRICT is defined, so with the macros of each file that includes it. */
#ifdef STRICT
#define CHECKED 1
#else
#define CHECKED 0
#endif

#include "slot.h"
