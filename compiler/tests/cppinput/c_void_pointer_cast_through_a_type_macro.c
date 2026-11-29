/* A void* converted to an object pointer whose type a macro spells: vorbis's mdct.c
   `DATA_TYPE *T=_ogg_malloc(sizeof(*T)*(n+n/4));`, where mdct.h makes DATA_TYPE float. kpp converts a void* to
   another pointer only with a cast, and the conversion spelled the cast's type as the declaration does,
   `(REG_TYPE**)`, a name kpp does not have ("'REG_TYPE' is not declared"): the macro is written out at its
   uses. The cast's type has the macros written out, `(const int**)`. `_ogg_malloc`, ogg's os_types.h's name
   for malloc, is the file's own here, which the conversion did not read as malloc (no cast at all). */
#include <stdlib.h>

#define DATA_TYPE float
#define REG_TYPE int
#define _ogg_malloc malloc

int main(void)
{
  DATA_TYPE *values = _ogg_malloc(sizeof(*values) * 4);
  const REG_TYPE **rows = malloc(sizeof(*rows) * 2);
  values[3] = 1.5f;
  if (sizeof(*values) != sizeof(float) || values[3] != 1.5f || sizeof(**rows) != sizeof(int))
    return 1;
  free(values);
  free(rows);
  return 0;
}
