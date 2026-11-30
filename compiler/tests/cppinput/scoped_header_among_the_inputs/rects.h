/* The library's C interface: a version macro, a type and a function. */
#define RECTS_VERSION 1

typedef struct rects_rect
{
  int w;
} rects_rect;

int rects_area(rects_rect* rect, int height);
