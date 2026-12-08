#include "table.h"

/* this file's SUM, the first two values */
#define SUM(name) static int name##_sum(const struct entry *e) { return e[0].value + e[1].value; }

TABLE(more)
    { 4, 15 },
    { 5, 25 },
TABLE_END(more)

SUM(pair)

int other_sum(void)
{
    return pair_sum(more_table());
}
