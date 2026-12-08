/* A deprecation macro before `const struct`, as OpenSSL's OSSL_DEPRECATEDIN_3_0 before `const struct rsa_st
   *EVP_PKEY_get0_RSA(...)` (GCC's deprecated attribute in its build), and a noreturn macro of C11's spelling, as
   e_os2.h's `#define ossl_noreturn _Noreturn` before OPENSSL_die. */
#ifndef LIB_H
#define LIB_H

#define LIB_DEPRECATED(since) __attribute__((deprecated("Since lib " #since)))
#define LIB_DEPRECATEDIN_3 LIB_DEPRECATED(3.0)
#define lib_noreturn _Noreturn

struct rsa_st
{
    int bits;
};

LIB_DEPRECATEDIN_3 const struct rsa_st *get0_rsa(const struct rsa_st *r);
LIB_DEPRECATEDIN_3 const int *get0_bits(const struct rsa_st *r);
lib_noreturn void lib_die(int code);

#endif
