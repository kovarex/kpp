/* For interop/c_import_typedef_named_like_a_kpp_number_type_is_the_headers.kpp: the functions, with C's layout of Reading. */
#include "c_import_typedef_named_like_a_kpp_number_type_is_the_headers.h"

Reading reading_made(u32 value, i16 step)
{
  Reading r = { value, step };
  return r;
}

u32 reading_total(const Reading* readings, int count)
{
  u32 total = 0;
  for (int i = 0; i < count; ++i)
    total += readings[i].value * (u32)readings[i].step;
  return total;
}

int reading_size(void) { return (int)sizeof(Reading); }
