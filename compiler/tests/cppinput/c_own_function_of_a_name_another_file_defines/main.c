/* Static functions of a name that two files define, each its own, of other parameters: OpenSSL's argon2.c, scrypt.c
   and ecx_kmgmt.c each define a static set_property_query, which takes a KDF_ARGON2*, a KDF_SCRYPT* and an ECX_KEY*,
   and null_prov.c and cipher_null.c each a static null_final, of (unsigned char *, NULLMD_CTX *) and of (void *,
   unsigned char *, size_t *, size_t), which cipher_null.c declares through its type's alias first, `static
   OSSL_FUNC_cipher_final_fn null_final;`. kpp's parse has one scope for the program, where C's translation unit has its
   own: it resolved `set_property_query(ctx, p->data)` to none of them, and gave the void* data to the const char*
   without a cast, and it took null_prov.c's `null_final(out, ctx)` for cipher_null.c's variable of the function type,
   whose first parameter is a void* (until 2026-12-08). The conversion converts a call's arguments for the file's own
   function of the name. */
#include "types.h"

int main(void)
{
  char text[] = "query";
  PARAM p = {text};
  A a = {""};
  B b = {"", 0};
  NULL_CTX ctx = {0};
  unsigned char out[4] = {0, 0, 0, 0};
  return a_set(&a, &p) && b_set(&b, &p) && a.q == text && b.q == text && b.n == 1 && a_final(&ctx, out) &&
         b_final(&ctx, out) && out[0] == 4 && out[1] == 7 ? 0 : 1;
}
