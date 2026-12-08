/* The library's own time.h, beside clock.h, as OpenSSL's include/internal/time.h beside internal/e_os.h, which
   includes <time.h>: C's `#include <time.h>` never finds it beside the file, only in the include directories, and
   clock.h reads no LIB_TICKS_PER_SECOND of it. */
#ifndef INTERNAL_TIME_H
#define INTERNAL_TIME_H

#define LIB_TICKS_PER_SECOND 1000

typedef struct
{
    unsigned long ticks;
} LIB_TIME;

static LIB_TIME lib_time_of(unsigned long seconds)
{
    LIB_TIME t = { seconds * LIB_TICKS_PER_SECOND };
    return t;
}

#endif
