#include "macros.h"

/* SELF(4)'s expansion names SELF, which C leaves as it is there: a call of the function */
int (SELF)(int x)
{
    return x;
}

int self(void)
{
    return SELF(4);
}
