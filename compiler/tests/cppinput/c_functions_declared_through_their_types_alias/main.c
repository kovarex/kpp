/* A function declared through its type's alias (`static encode_fn rsa_encode;`) in a macro's expansion at file scope,
   which defines the function too, or in a file where another file defines it: OpenSSL's providers, whose MAKE_ENCODER
   declares `static OSSL_FUNC_encoder_encode_fn rsa_to_PrivateKeyInfo_der_encode;` before it defines the function, and
   provider_core.c's `OSSL_FUNC_BIO_new_file_fn ossl_core_bio_new_file;`, a type OSSL_CORE_MAKE_FUNC makes. kpp read
   each such declaration as a variable of the function's name, "declared twice" (1,361 errors of kpp's check of
   OpenSSL's conversion, until 2026-12-08). The declaration goes, as the parse's declarations through a function type's
   alias do: a C program that links has no object of a function's name. */
#include "core.h"

int main(void)
{
  return rsa_run(1) == 12 && dsa_run(2) == 23 && core_run(3) == 12 ? 0 : 1;
}
