/* A macro of attributes that lay nothing out, or of none, is the same macro to the conversion either way: SDL's
   SDL_DECLSPEC is `__attribute__ ((visibility("default")))` in SDL_begin_code.h, where each public header is
   converted, and nothing in SDL_internal.h, which defines it first for the library's own files, where an #include
   of a public header was an error (C preprocesses it otherwise there). And a name defined so several times is
   nothing to the parse, as it was defined once: SDL_stdinc.h's `extern SDL_DECLSPEC SDL_MALLOC SDL_ALLOC_SIZE2(1, 2)
   void * SDLCALL SDL_calloc(size_t nmemb, size_t size);` declared nothing. */
#ifndef LIB_H
#define LIB_H

#include <stddef.h>

#ifndef LIB_DECLSPEC
#define LIB_DECLSPEC __attribute__ ((visibility("default")))
#endif
#define LIB_MALLOC __attribute__((malloc))
#define LIB_ALLOC_SIZE2(p1, p2) __attribute__((alloc_size(p1, p2)))
#define LIBCALL

extern LIB_DECLSPEC LIB_MALLOC LIB_ALLOC_SIZE2(1, 2) void * LIBCALL lib_calloc(size_t count, size_t size);
extern LIB_DECLSPEC int LIBCALL lib_value(void);

#endif
