#include <stdlib.h>
#include "lib.h"

const struct rsa_st *get0_rsa(const struct rsa_st *r)
{
    return r;
}

const int *get0_bits(const struct rsa_st *r)
{
    return &r->bits;
}

void lib_die(int code)
{
    exit(code);
}

int main(void)
{
    struct rsa_st key = { 2048 };
    if (get0_rsa(&key)->bits != 2048 || *get0_bits(&key) != 2048)
        lib_die(1);
    return 0;
}
