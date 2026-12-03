/* rects, a header-only C library: its declarations and, under RECTS_IMPLEMENTATION, its implementation, static to
   the file that includes it under RECTS_STATIC (as stb_truetype.h is under STBTT_STATIC). */
#ifndef RECTS_H
#define RECTS_H

#ifdef RECTS_STATIC
#define RECTS_DEF static
#else
#define RECTS_DEF extern
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned char rects_byte;

typedef struct rects_rect
{
  int w;
} rects_rect;

RECTS_DEF int rects_area(rects_rect* rect, rects_byte height);

#ifdef __cplusplus
}
#endif

#endif

#ifdef RECTS_IMPLEMENTATION
#ifndef RECTS_SCALE
#define RECTS_SCALE 1
#endif

RECTS_DEF int rects_area(rects_rect* rect, rects_byte height)
{
  return rect->w * height * RECTS_SCALE;
}
#endif
