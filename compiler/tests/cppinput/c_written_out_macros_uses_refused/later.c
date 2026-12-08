#include "macros.h"

/* LATER(1)'s expansion ends with APPLY, whose arguments C takes from the text after the use, `(2)` */
int later(void)
{
    return LATER(1)(2);
}
