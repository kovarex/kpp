/* A C library whose list of files (its sources.txt: SDL3's, the files of its Linux build) names its headers too, each a
   file given alone: a header that a .c file of the library includes, through other headers too, is that file's text,
   as any header of the library is, not a header-only library's implementation (stb_truetype.h, fontstash.h), which a
   header given alone was taken for. Its statics were private to it, SDL_utils_c.h's SDL_FORCE_INLINE SDL_ObjectValid
   among them ("'SDL_ObjectValid' is private to SDL3/src/SDL_utils_c.kpp", 277 of SDL3's check), and its names no
   header's, so a struct a .c file defines that it names was private to that file, and so was each function whose
   declaration names it (SDL_hashtable.h's SDL_HashTable, SDL_CreateHashTable's result). */
#include "table.h"

int main(void)
{
  Table *table = table_create(3);
  int good = table_size(table) == 3 && table_twice(2) == 4;
  table_destroy(table);
  return good ? 0 : 1;
}
