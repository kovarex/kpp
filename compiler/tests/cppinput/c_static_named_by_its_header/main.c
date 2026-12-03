/* A .c file's static that a header it includes names: vorbisenc.c defines `static const
   vorbis_info_mapping0 _map_nominal[2]` and then includes modes/residue_44.h, whose tables point to it.
   In C the header is part of the .c file's text; in kpp it is a file of its own, and the .c file's
   statics are private to it ("'_map_nominal' is private to vorbisenc.kpp"). Such a static is the
   program's, its `static` gone, as a header's own statics' is. */
static const int nominal[2] = {7, 9};

static int twice(int x)
{
  return x * 2;
}

#include "tables.h"

int main(void)
{
  return templates[1].values[1] == 9 && templates[0].scale(2) == 4 ? 0 : 1;
}
