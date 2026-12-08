// cppinput: `#pragma once` headers that include each other (an include cycle), each testing after its #include of
// the other a macro it defines at its end: first.h tests FIRST_DONE, second.h SECOND_DONE. C++ reads the #include of
// the header being included first as nothing (its `#pragma once`), so the test reads the macro undefined, wherever the
// cycle begins: firstMode() is 2 and secondMode() 3. Where the other header is included first, it reads all of this
// one, which defines the macro: what the other leaves defined where the converter preprocessed it from its first line,
// which is not what it leaves where this header includes it. (With include guards, the guard this header defines
// before its #include tells so.)
#pragma once
#include "second.h"
#ifdef FIRST_DONE
inline int firstMode() { return 1; }
#else
inline int firstMode() { return 2; }
#endif
#define FIRST_DONE 1
