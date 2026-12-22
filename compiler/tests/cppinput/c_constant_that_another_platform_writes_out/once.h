/* A scoped library's interface (interface.txt), one of whose macros is a number on Windows alone: a constant of the
   library's scope there, whose uses name it, and written out at its uses elsewhere (OpenSSL's CRYPTO_ONCE_STATIC_INIT, 0
   or pthread.h's PTHREAD_ONCE_INIT). The platforms' merge chooses between the name and what is written out. */
#ifndef ONCE_H
#define ONCE_H

#ifdef _WIN32
typedef long ONCE;
#  define ONCE_INIT 0
#else
typedef struct
{
  int state;
  int waiting;
} ONCE;
#  define ONCE_INIT { 0, 0 }
#endif

/* (a number everywhere, its uses alike) */
#ifdef _WIN32
#  define ONCE_DONE 2
#else
#  define ONCE_DONE 1
#endif

#endif
