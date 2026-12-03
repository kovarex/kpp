/* A C library whose every file includes its internal header first, which defines the library's macros and then
   includes its interface, whose headers test them: SDL3's SDL_internal.h, which defines _GNU_SOURCE and includes
   stdlib.h and float.h, then SDL.h, which includes SDL_stdinc.h, whose `#ifndef alloca` and `#ifdef FLT_EPSILON`
   the C build answers by them. overrides/includer-headers.txt gives every header internal.h's macros (`*`): one it
   reaches, through api.h here, where it reaches it, any other as internal.h leaves them. base.h was preprocessed
   alone, so as no file includes it (STEP 1), and api.h's include of it inside internal.h was an error ("before
   internal.h gives it its macros"). */
#ifndef INTERNAL_H
#define INTERNAL_H

#define FAST_PATH 1

#include "api.h"

#endif
