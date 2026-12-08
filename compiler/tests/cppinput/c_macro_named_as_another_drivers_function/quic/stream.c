#include "../internal/ring.h"

/* (a user of the header's ring, as quic_sstream.c is of ring_buf.h's) */
static struct ring sent;

size_t stream_push(size_t count)
{
  return ring_push(&sent, count);
}
