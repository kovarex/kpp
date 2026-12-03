/* A default its includers may give first (stb_truetype.h's allocator, STBTT_malloc, which fontstash.h defines before
   it includes it): C skips this #define where an includer has LEVEL, which goes on with its own value. The
   converter preprocesses the header once, without LEVEL; at main.c's #include it preprocesses it again as C does
   there, and main.c goes on with C's macros. Its code uses LEVEL nowhere, so its one conversion is each includer's. */
#ifndef LEVEL_H
#define LEVEL_H
#ifndef LEVEL
#define LEVEL 1
#endif

int helper_level(void);
#endif
