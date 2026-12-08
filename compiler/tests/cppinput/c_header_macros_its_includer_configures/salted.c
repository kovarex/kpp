/* A C file that defines a macro before including a header whose #if lines test it, so that the header's macros are
   otherwise there: OpenSSL's crypto/des/fcrypt_b.c, `#define DES_FCRYPT` `#include "des_local.h"`, whose D_ENCRYPT
   loads each round's data with the salt (LOAD_DATA). The conversion wrote the header's macros out as the header alone
   defines them, so DES_fcrypt ignored its salt and destest's test_des_crypt failed (until 2026-12-08): a header's
   function-like macro the file's own #defines make otherwise is now written out as C has it there, through the
   header's other macros too. */
#define SALTED
#include "cipher_local.h"

unsigned salted_round(unsigned l, unsigned r, unsigned s, unsigned salt)
{
  ROUND(l, r, s, salt);
  return l;
}

unsigned salted_mix(unsigned x)
{
  return MIX(x);
}
