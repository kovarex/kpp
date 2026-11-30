/* Around each header's declarations, after close.h has #undef'd its BEGIN_H (SDL_begin_code.h): read again and
   again in one file, where C skips the group of each #ifndef as one it read before, the group defining the name its
   #ifndef reads, as it is there, and nothing otherwise. */
#ifdef BEGIN_H
#error begin.h inside begin.h
#endif
#define BEGIN_H

#ifndef EXPORT
#define EXPORT extern
#endif
