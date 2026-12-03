/* A guard of half the file (zstd's fse.h, FSE_H): no include guard, so C reads it again at a second #include, and
   skips its first group as one it read before: the group defines HALF_H, which its #ifndef reads, and HALF_BASE, as
   they are there. */
#ifndef HALF_H
#define HALF_H
#define HALF_BASE 10
int half_value(void);
#endif

#if defined(HALF_MORE) && !defined(HALF_H_MORE)
#define HALF_H_MORE
#define HALF_EXTRA 5
#endif
