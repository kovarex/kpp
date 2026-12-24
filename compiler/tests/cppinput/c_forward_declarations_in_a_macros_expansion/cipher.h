#ifndef CIPHER_H
#define CIPHER_H

typedef struct cipher_st
{
  const char *name;
  int bits;
  struct cipher_st *next;
} CIPHER;

struct list_st_cipher
{
  CIPHER *head;
  int count;
};

CIPHER *cipher_aes_128(void);
CIPHER *cipher_aes_256(void);
int cipher_registered(void);

/* (these stay: one that says what its definition does not, and one that no file defines) */
__attribute__((noreturn)) void cipher_aes_fail(void);
int cipher_in_hardware(const CIPHER *cipher);

#endif
