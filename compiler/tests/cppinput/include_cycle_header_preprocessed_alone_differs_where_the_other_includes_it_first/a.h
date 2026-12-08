// cppinput: a header whose lines read a macro that the header including it back defines (an include cycle), where the
// converter preprocesses it alone first: a.h tests FROM_B, which b.h defines before it includes a.h, and a.h includes
// b.h. main.cpp includes b.h, so C++ reads a.h inside b.h, with FROM_B, and aMode() is 1; a file that included a.h
// first would have aMode() 2, which is a.h preprocessed from its first line, as the converter does. The converter,
// which converts a header once, refuses it: a header preprocessed otherwise where its includer includes it.
#ifndef A_H
#define A_H
#ifdef FROM_B
inline int aMode() { return 1; }
#else
inline int aMode() { return 2; }
#endif
#include "b.h"
#endif
