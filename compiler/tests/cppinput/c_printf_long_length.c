/* printf's l is C's long: 32 bits on Windows, 64 on Linux and FreeBSD (LP64). The printf rewrite took it for 32 bits
   everywhere, so on Linux `%lu` of a 64-bit value was written uint32_t(x), its low 32 bits: glibc's PRIu64 is
   `"l" "u"` (SDL_stdinc.h's SDL_PRIu64 is PRIu64, as a library's system headers give it), and `%lu` of a size_t is
   common. An l conversion's piece is C's long now, `(unsigned long)(x)`, the bits printf reads on each platform, and
   a value that prints the same there is written as it is: a u64 of `%lu` on Linux as of Windows' `%llu`, so that
   the platforms' texts are one. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <inttypes.h>

#define LIB_PRIu64 PRIu64
#define LIB_PRId64 PRId64
#define LIB_PRIx64 PRIx64

int main(void)
{
  uint64_t big = 5000000000ull;
  int64_t negative = -5000000000ll;
  unsigned long count = 4000000000ul;
  long below = -7, ahead = 9;
  char text[200];
  FILE *f = tmpfile();
  if (!f)
    return 2;
  /* PRIu64, PRId64 and PRIx64 of their types and l of C's long as they are, l of a long's other signedness cast to it */
  fprintf(f, "%" LIB_PRIu64 " %" LIB_PRId64 " %" LIB_PRIx64 " %lu %ld %lx %lu %ld %lu %lx\n", big, negative, big, count, below, count,
          (unsigned long)big, 5L, ahead, ahead);
  rewind(f);
  if (!fgets(text, sizeof(text), f))
    return 3;
  fclose(f);
  /* (unsigned long)big is 5000000000 where long has 64 bits, 705032704 where it has 32 */
  return strcmp(text, sizeof(long) == 8 ? "5000000000 -5000000000 12a05f200 4000000000 -7 ee6b2800 5000000000 5 9 9\n"
                                        : "5000000000 -5000000000 12a05f200 4000000000 -7 ee6b2800 705032704 5 9 9\n") == 0 ? 0 : 1;
}
