#include "../internal/ring.h"

struct stream
{
  int id;
  struct ring ring;
  struct ring *rings, *spare;
};

/* (members named so of an unnamed struct and of a function pointer) */
struct state
{
  struct
  {
    int used;
  } ring;
  int (*size)(const struct ring *ring);
};

struct ops
{
  int (*ring)(const struct ring *r);
};

static int ring_size(const struct ring *ring)
{
  return ring->head - ring->tail;
}

static void advance(struct stream *s, struct state *st, int n)
{
  s->ring.head += n;
  st->ring.used = 1;
}

int stream_value(void)
{
  struct stream s = {7, {0, 0}};
  struct state st = {{0}, ring_size};
  struct ops o = {ring_size};
  advance(&s, &st, 5);
  struct ring *r = &s.ring;
  r->tail = 2;
  s.rings = r;
  return st.ring.used && o.ring(&s.ring) == st.size(r) ? s.rings->head * 10 + s.ring.tail : -1;
}
