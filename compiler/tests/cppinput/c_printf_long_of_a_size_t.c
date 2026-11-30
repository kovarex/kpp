/* `%lu` of a size_t, as a C program written for Linux prints one: printf reads C's long, 64 bits on Linux, where the
   size_t prints as it is, and 32 on Windows, where its piece is cast, `(unsigned long)(size)`, the bits printf reads
   there. The format is one text on both, so the piece is marked, as a macro's use is, and the platforms' merge writes
   the statement for each. Until 2026-11-30 it was uint32_t(size) on both, 32 bits on Linux too. */
#include <stdio.h>
#include <string.h>

int main(void)
{
  size_t size = (size_t)6000000000ull;
  char text[64];
  FILE *f = tmpfile();
  if (!f)
    return 2;
  fprintf(f, "%lu\n", size);
  rewind(f);
  if (!fgets(text, sizeof(text), f))
    return 3;
  fclose(f);
  /* the low 32 bits where long has 32: 6000000000 - 2^32 */
  return strcmp(text, sizeof(long) == 8 ? "6000000000\n" : "1705032704\n") == 0 ? 0 : 1;
}
