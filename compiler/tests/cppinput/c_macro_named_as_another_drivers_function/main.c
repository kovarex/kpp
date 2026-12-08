/* A function-like macro of the name of another file's function: OpenSSL's bss_dgram_pair.c has its own struct ring_buf
   and `#define ring_buf_push(r, num_bytes) ring_buf_push_pop((r), 0, (num_bytes))`, and calls `ring_buf_push(&b->rbuf,
   dst_len)`, where include/internal/ring_buf.h, which the QUIC streams include, has the function ring_buf_push of
   another struct ring_buf. C calls the macro. The parse, whose one scope holds the header's function, takes the
   function, and that function's parameter would have the address cast, `ring_push_pop(((bio_ring*)(&b->rbuf)), 0,
   (count))`, now that an address is typed as the pointer it is (c_addresses_given_between_the_core_and_its_drivers).
   The macro gives it to its own function, which takes it as it is. */
#include <stddef.h>

size_t stream_push(size_t count);
size_t pair_push(size_t count);

int main(void)
{
  if (stream_push(3) != 3 || stream_push(2) != 5)
    return 1;
  if (pair_push(4) != 3 || pair_push(2) != 4)
    return 2;
  return 0;
}
