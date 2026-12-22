#include <stddef.h>
#include <stdlib.h>
#include "cipher.h"
#include "list.h"

/* (its own, of a name main.c has one of too) */
struct list_st_item
{
  CIPHER *head;
  int count;
};

DEFINE_LIST(item, CIPHER);
DEFINE_LIST(cipher, CIPHER);

/* (as e_aes.c's BLOCK_CIPHER_generic_pack, whose text is the uses of the macro that defines them) */
#define DEFINE_CIPHER(name, bits)                             \
  static CIPHER name##_##bits = {#name, bits, NULL};          \
  CIPHER *cipher_##name##_##bits(void) { return &name##_##bits; }
#define DEFINE_FAIL(name) void cipher_##name##_fail(void) { exit(3); }
#define DEFINE_CIPHERS(name) DEFINE_CIPHER(name, 128) DEFINE_CIPHER(name, 256) DEFINE_FAIL(name)

DEFINE_CIPHERS(aes)

int cipher_registered(void)
{
  struct list_st_item own = {NULL, 0};
  struct list_st_cipher ciphers = {NULL, 0};
  list_item_push(&own, cipher_aes_128());
  list_cipher_push(&ciphers, cipher_aes_256());
  return own.count + ciphers.count;
}
