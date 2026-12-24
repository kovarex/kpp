/* kpp needs no forward declaration, and the conversion removes each whose definition its parse sees. It parses no macro's
   expansion, which may hold the declaration or the definition: OpenSSL's list.h ends DEFINE_LIST_OF_IMPL with `struct
   ossl_list_st_##name`, for the `;` after its use, which stayed without the `private` of a .c file's struct ("declared
   without private here and private at ..."), and its evp.h declares the functions that e_aes.c's BLOCK_CIPHER_generic
   defines. A type or a function that the program defines nowhere for the file to see keeps its declaration. */
#include <stddef.h>
#include "cipher.h"
#include "list.h"

FORWARD(item_st)
FORWARD(cipher_st)
FORWARD(engine_st)

typedef struct item_st
{
  int value;
  struct item_st *next;
} ITEM;

struct list_st_item
{
  ITEM *head;
  int count;
};

DEFINE_LIST(item, ITEM);
FORWARD(list_st_item) FORWARD(list_st_cipher)

static int has_engine(const struct engine_st *engine)
{
  return engine != NULL;
}

int main(void)
{
  struct list_st_item list = {NULL, 0};
  ITEM a = {1, NULL}, b = {2, NULL};
  list_item_push(&list, &a);
  list_item_push(&list, &b);
  if (list.count != 2 || list.head->value != 2 || cipher_registered() != 2 || has_engine(NULL))
    cipher_aes_fail();
  return cipher_aes_128()->bits == 128 && cipher_aes_256()->bits == 256 ? 0 : 1;
}
