/* The library's own time.h, beside clock.h, given to the conversion as a file of its own (as OpenSSL's sources.txt
   names include/internal/time.h): a root that is a file is no include directory, and C's `#include <time.h>` in clock.h
   never finds this one, nor reads its LIB_TICKS_PER_SECOND. */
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
