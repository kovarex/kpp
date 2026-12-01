int step3(int x)
{
    return x * 3;
}

#define core_step step3
#define core_twice twice_by_mistake
#undef core_twice
#include "core.h"

static const Symbols *ctx;

#include "wrap.h"

static int realOpen(int x)
{
    return x + 1;
}

static int realClose(int x)
{
    return x - 1;
}

int main(void)
{
    Symbols symbols = {realOpen, realClose};
    ctx = &symbols;
    if (device_open(1) != 2 || device_close(5) != 4)
        return 1;
    if (openStepped(&symbols, 2) != 7)
        return 2;
    if (core_twice(4) != 8)
        return 3;
    return 0;
}
