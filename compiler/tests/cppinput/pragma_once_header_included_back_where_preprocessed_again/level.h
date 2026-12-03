// A default its includers may give first, in a header that includes step.h, which includes it back: C++ skips that
// #include, as the file is open (#pragma once). At main.cpp's #include, where LEVEL is 0, the converter preprocesses
// the header again as C++ does there, and step.h with it, whose #if line reads LEVEL too; step.h's #include of this
// header is one C++ skips there as well, which the converter preprocessed again inside step.h, and step.h inside it,
// until it gave up, refusing the #include.
#pragma once
#ifndef LEVEL
#define LEVEL 1
#endif
#include "step.h"
