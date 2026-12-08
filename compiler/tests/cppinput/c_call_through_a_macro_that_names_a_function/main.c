/* A call through an object-like macro that names a function, a header's or the file's own: OpenSSL's bss_file.c calls
   `UP_fclose(a->ptr)` of its BIO's void* ptr, bio_local.h's `#define UP_fclose fclose` off Windows, and
   legacy_blake2.c's `#define blake2s_update ossl_blake2s_update` gives EVP_MD_CTX_get0_md_data's void* to a
   BLAKE2S_CTX*. kpp's parse reads the macro's name, which declares nothing, so the conversion converted no argument,
   and the void* went to the function's pointer without a cast (until 2026-12-08). The conversion converts the
   arguments for the function the macro names: a system function, as kpp's C import declares it, or the library's. */
#include "lib.h"

int length_of(void *text);
int update_it(void);

int main(void)
{
  char text[] = "four";
  return length_of(text) == 4 && update_it() == 2 && ctx_n() == 5 ? 0 : 1;
}
