#include "stack.h"
#include "table.h"

typedef struct item_st
{
    int value;
} ITEM;

DEFINE_STACK_OF(ITEM)

/* This file's own SUM, which other.c defines otherwise: each file's uses are its own (OpenSSL's cipher_aes_wrp.c and
   cipher_aes_xts.c each define IMPLEMENT_cipher). */
#define SUM(name) static int name##_sum(const struct entry *e) { int s = 0; for (; e->key; ++e) s += e->value; return s; }

TABLE(numbers)
    { 1, 10 },
    { 2, 20 },
TABLE_END(numbers)

static const struct entry others[] = {
    { 3, 30 },
TABLE_CLOSE

SUM(table)

int other_sum(void);

int main(void)
{
    ITEM a = { 5 }, b = { 7 };
    STACK_OF(ITEM) stack = { { &a, &a, &a, &a }, 0 };
    LAST_OF(ITEM) top = &stack;
    sk_ITEM_push(top, &a);
    sk_ITEM_push(top, &b);
    if (stack.count != 2 || stack.items[1]->value != 7)
        return 1;
    if (table_sum(numbers_table()) != 30 || table_sum(others) != 30)
        return 2;
    return other_sum() == 40 ? 0 : 3;
}
