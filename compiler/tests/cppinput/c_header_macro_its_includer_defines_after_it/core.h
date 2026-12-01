#ifndef CORE_H
#define CORE_H

/* The symbols a library loads, which its code calls through (SDL3's SDL_udev.h, SDL_UDEV_Symbols). main.c includes
   this header first and wrap.h after it, whose macros name these members (SDL_hidapi.c's SDL_hidapi_linux.h, `#define
   udev_new udev_ctx->udev_new`): C reads this file without them. The converter gave a header every macro its includer
   sees, and wrote the members `int (*ctx->device_open)(int);`, which kpp does not parse, and this file's call through
   s `s->ctx->device_open(...)`. main.c's core_step, defined before its #include of this file, holds here, as in C. */
typedef struct Symbols
{
    int (*device_open)(int);
    int (*device_close)(int);
} Symbols;

static int openStepped(const Symbols *s, int x)
{
    return s->device_open(core_step(x));
}

/* main.c defines core_twice and #undefs it before its #include of this file: C reads this name as it is. */
static int core_twice(int x)
{
    return 2 * x;
}

#endif
