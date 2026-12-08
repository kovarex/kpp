/* A value of a struct's braces that is a macro's use whose expansion is the struct's braces: OpenSSL's params.h
   `OSSL_PARAM_utf8_string(key, addr, sz)`, whose body is OSSL_PARAM_DEFN's `{ (key), (type), (addr), (sz),
   OSSL_PARAM_UNMODIFIED }`, and the object-like OSSL_PARAM_END, `{ NULL, 0, NULL, 0, 0 }`. kmac_prov.c's
   `OSSL_PARAM_utf8_string("digest", OSSL_DIGEST_NAME_KECCAK_KMAC128, sizeof(...))` gives a string to the `void *data`,
   which kpp takes with a cast. The conversion followed no member of braces it did not see, and wrote none (until
   2026-12-08): the arguments that are the members' values are converted to their types, and the values after the use
   are the next members'. */
#include <stddef.h>

typedef struct
{
  const char *key;
  unsigned int data_type;
  void *data;
  size_t data_size;
} PARAM;

#define PARAM_DEFN(key, type, addr, sz) {(key), (type), (addr), (sz)}
#define PARAM_utf8_string(key, addr, sz) PARAM_DEFN((key), 4, (addr), sz)
#define PARAM_END {NULL, 0, NULL, 0}

static const PARAM params[] = {PARAM_utf8_string("digest", "KECCAK", sizeof("KECCAK")), PARAM_END};

int main(void)
{
  return params[0].data_size == 7 && ((const char *)params[0].data)[0] == 'K' && params[1].key == NULL ? 0 : 1;
}
