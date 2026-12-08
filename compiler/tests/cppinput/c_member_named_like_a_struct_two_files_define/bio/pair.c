/* (a struct of its own of the name internal/ring.h's has, as bss_dgram_pair.c's struct ring_buf) */
struct ring
{
  char data[4];
  int count;
};

int pair_value(void)
{
  struct ring r = {{1, 2, 3, 4}, 4};
  return r.data[3] * r.count;
}
