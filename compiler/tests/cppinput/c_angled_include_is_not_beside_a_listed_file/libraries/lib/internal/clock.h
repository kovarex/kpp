/* The C library's time.h, whose time_t and time() this header uses: `#include <time.h>` is not the time.h beside it,
   which defines LIB_TICKS_PER_SECOND. */
#ifndef INTERNAL_CLOCK_H
#define INTERNAL_CLOCK_H

#include <time.h>

#ifndef LIB_TICKS_PER_SECOND
# define CLOCK_UNITS 1
#else
# define CLOCK_UNITS LIB_TICKS_PER_SECOND
#endif

static int clock_units(void)
{
    time_t now = time(NULL);
    return now > 0 ? CLOCK_UNITS : 0;
}

#endif
