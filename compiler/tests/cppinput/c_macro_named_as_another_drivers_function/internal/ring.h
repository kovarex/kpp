#ifndef RING_H
#define RING_H

#include <stddef.h>

/* (the streams' ring, as OpenSSL's include/internal/ring_buf.h has its struct ring_buf and its static inline functions,
   ring_buf_push among them) */
struct ring
{
  unsigned char data[16];
  size_t head;
};

static inline size_t ring_push(struct ring *r, size_t count)
{
  r->head += count;
  return r->head;
}

#endif
