#include "core.h"

/* (functions another file defines, declared through their type's alias: one of a type a macro makes, as provider_core.c's
   `OSSL_FUNC_BIO_new_file_fn ossl_core_bio_new_file;`, and one that file defines under a macro of another name, as
   provider_predefined.c's `OSSL_provider_init_fn ossl_legacy_provider_init;`, which legacyprov.c defines as
   `OSSL_provider_init` under `#define OSSL_provider_init ossl_legacy_provider_init`) */
bio_new_fn core_bio_new;
encode_fn legacy_provider_init;

int core_run(int x)
{
  int c = 2;
  return core_bio_new(x) + legacy_provider_init(&c, x);
}
