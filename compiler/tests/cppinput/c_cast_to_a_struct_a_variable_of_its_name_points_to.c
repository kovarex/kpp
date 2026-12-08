/* A cast to a struct whose name the variable given the value has: OpenSSL's tls13tickettest.c keeps its ticket counts
   in a `struct stats`, which SSL_get_ex_data returns as a void*, `struct stats *stats = SSL_get_ex_data(ssl,
   stats_idx);`. From its declarator on, `stats` names the variable, in C as in kpp: the converter's cast is written
   with the struct's keyword, `(struct stats*)`, where `(stats*)` was the variable times the call ("'stats' is a
   variable, not a type: a cast's target is a type"). An assignment to such a variable too, a union's and a pointer to
   const's; another variable's cast keeps the name alone. */
#include <stddef.h>

struct stats {
    int tickets;
};

union slot {
    int number;
    float real;
};

static struct stats storage;
static union slot slots[2];

static void *get_data(int which)
{
    return which ? (void *)&slots[which - 1] : (void *)&storage;
}

static int count(void)
{
    struct stats *stats = get_data(0);
    const struct stats *seen;
    struct stats *other = get_data(0);
    if (stats == NULL)
        return 0;
    stats->tickets++;
    stats = get_data(0);
    seen = get_data(0);
    return stats->tickets + seen->tickets + other->tickets;
}

static int read_only(void)
{
    const struct stats *stats = get_data(0);
    return stats->tickets;
}

static int use_slot(void)
{
    union slot *slot = get_data(2);
    slot->number = 4;
    return slots[1].number;
}

int main(void)
{
    if (count() != 3)
        return 1;
    if (read_only() != 1 || use_slot() != 4)
        return 2;
    return 0;
}
