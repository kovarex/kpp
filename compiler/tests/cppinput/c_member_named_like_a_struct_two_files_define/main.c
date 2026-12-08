/* A member named as its struct, `struct ring ring;`, where the library defines two structs of the name, each in its
   own files: OpenSSL's quic_sstream.c `struct ring_buf ring_buf;` of include/internal/ring_buf.h's struct, which
   crypto/bio/bss_dgram_pair.c defines a struct ring_buf of its own beside. The conversion names each struct after its
   directory (internal_ring, bio_ring), and the member keeps its name, which its uses reach through `.` and `->`: until
   2026-12-08 it was renamed with the struct, `struct internal_ring internal_ring;`, and `s->ring` named no member. */
int pair_value(void);
int stream_value(void);

int main(void)
{
  return pair_value() == 16 && stream_value() == 52 ? 0 : 1;
}
