/* cppinput: a scoped library's names inside this file's macros are qualified as in its code
   (--convert-library): the library widening, c_scoped_library_names_in_macros.uses\widening\, whose C
   interface widening.h is parsed with this file and not written (c-headers.txt, as opusfile parses opus's
   headers). Two of opusfile's uses of opus failed to build:
   - an object macro's body written out inside a function-like macro's argument (opusfile.c's
     `OP_MIN(2*chunk_size,OP_CHUNK_SIZE_MAX)`, with `#define OP_CHUNK_SIZE_MAX (1024*(opus_int32)1024)`)
     kept the library's names bare: `'opus_int32' is not declared`;
   - the library's type macro inside an argument (`OP_UNLIKELY(pos!=(opus_int64)_initial_bytes)`, opus_types.h's
     `#define opus_int64 long long` on Windows) was qualified and then written out after the qualifier:
     `(opus::long long)`, which does not parse. */
#include "widening.h"

#define CHUNK_MAX (1024 * (widening_int)1024)
#define SMALLER(a, b) ((a) < (b) ? (a) : (b))
#define LIKELY(x) (x)

int main(void)
{
  widening_int chunk = 4096;
  widening_wide wide = 1048576;
  chunk = SMALLER(2 * chunk, CHUNK_MAX);
  if (LIKELY(wide != (widening_wide)chunk * 128))
    return 1;
  return widening_twice(chunk) == 16384 ? 0 : 2;
}
