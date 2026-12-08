// cppinput: a header included again while the converter preprocesses it, an include cycle (Bullet's
// btSimplexSolverInterface.h defines NO_VIRTUAL_INTERFACE and includes btVoronoiSimplexSolver.h, which includes it and
// tests the name): config.h defines FAST_PATH and includes path.h, which includes config.h and tests FAST_PATH. C++ reads
// config.h's lines there whichever file is included first, so path.h has FAST_PATH, and so does its conversion.
#ifndef CONFIG_H
#define CONFIG_H

#define FAST_PATH 1
#include "path.h"

#endif
