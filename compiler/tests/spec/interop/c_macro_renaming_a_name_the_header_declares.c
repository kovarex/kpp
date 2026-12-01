/* The C side of c_macro_renaming_a_name_the_header_declares.kpp: both functions of the header, each saying
   which one was called and the size it was given. */
#include "c_macro_renaming_a_name_the_header_declares.h"
#undef ENTRY
#undef first

int firstWide(WIDE_ENTRY* entry)
{
  return 2000 + entry->size;
}

int first(PENTRY entry)
{
  return 1000 + entry->size;
}
