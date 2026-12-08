#include "internal/clock.h"
#include "internal/time.h"

int main(void)
{
    LIB_TIME t = lib_time_of(5);
    return clock_units() == 1 && t.ticks == 5000 ? 0 : 1;
}
