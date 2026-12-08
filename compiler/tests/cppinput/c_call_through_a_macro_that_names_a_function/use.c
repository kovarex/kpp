#include "lib.h"

/* (the file's own macro that names the library's function, as legacy_blake2.c's `#define blake2s_update
   ossl_blake2s_update`) */
#define my_update ctx_update

int length_of(void *text)
{
  return (int)UP_strlen(text);
}

int update_it(void)
{
  return my_update(get_data(), "abc", 3) + UP_update(get_data(), "de", 2);
}
