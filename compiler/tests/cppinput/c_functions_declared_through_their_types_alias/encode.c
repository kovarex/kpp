#include "core.h"

/* (a function declared through its type's alias before its definition, both in the expansion, as encode_key2any.c's
   MAKE_ENCODER: `static OSSL_FUNC_encoder_encode_fn rsa_to_PrivateKeyInfo_der_encode;`, then its definition; and again
   in a later use after the function is defined, as cipher_aes.c's IMPLEMENT_cts_cipher after IMPLEMENT_generic_cipher) */
#define MAKE_ENCODER(name, add)                                                                                         \
  static encode_fn name##_encode;                                                                                       \
  static int name##_encode(void *ctx, int x)                                                                            \
  {                                                                                                                     \
    return *(int *)ctx + x + add;                                                                                       \
  }                                                                                                                     \
  int name##_run(int x)                                                                                                 \
  {                                                                                                                     \
    int c = 1;                                                                                                          \
    return name##_encode(&c, x);                                                                                        \
  }
#define DECLARE_AGAIN(name) static encode_fn name##_encode;

MAKE_ENCODER(rsa, 10)
MAKE_ENCODER(dsa, 20)
DECLARE_AGAIN(rsa)
