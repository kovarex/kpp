#ifndef CIPHER_LOCAL_H
#define CIPHER_LOCAL_H

/* (a header of macros whose definitions its includer chooses, as OpenSSL's crypto/des/des_local.h, whose LOAD_DATA
   fcrypt_b.c salts by its `#define DES_FCRYPT` before including it) */
#ifdef SALTED
#define LOAD(r, s, u, salt) { unsigned tmp = (r) ^ (salt); u = tmp ^ (s); }
#define MIX(x) ((x) * 3u)
#else
#define LOAD(r, s, u, salt) { u = (r) ^ (s); }
#define MIX(x) ((x) * 5u)
#endif

/* (one of the header's own that uses them, the same text either way, as des_local.h's D_ENCRYPT) */
#define ROUND(l, r, s, salt) { unsigned u; LOAD(r, s, u, salt); l ^= u; }

unsigned plain_round(unsigned l, unsigned r, unsigned s);
unsigned plain_mix(unsigned x);
unsigned salted_round(unsigned l, unsigned r, unsigned s, unsigned salt);
unsigned salted_mix(unsigned x);

#endif
