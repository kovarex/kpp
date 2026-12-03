/* Reached through api.h: its #if tests internal.h's macro, which every file has here. */
#ifndef BASE_H
#define BASE_H

#ifdef FAST_PATH
#  define STEP 2
#else
#  define STEP 1
#endif

#endif
