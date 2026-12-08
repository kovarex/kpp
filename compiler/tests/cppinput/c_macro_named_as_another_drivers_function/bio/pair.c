#include <stddef.h>

/* (a ring of its own, as bss_dgram_pair.c's struct ring_buf, with a macro of the name of the header's function) */
struct ring
{
  size_t start, count;
};

static size_t ring_push_pop(struct ring *r, int pop, size_t count)
{
  if (pop)
    r->start += count;
  else
    r->count += count;
  return r->count - r->start;
}

#define ring_push(r, count) ring_push_pop((r), 0, (count))
#define ring_pop(r, count) ring_push_pop((r), 1, (count))

struct pair
{
  struct ring rbuf;
};

size_t pair_push(size_t count)
{
  static struct pair p;
  struct pair *b = &p;
  ring_push(&b->rbuf, count);
  return ring_pop(&b->rbuf, 1);
}
