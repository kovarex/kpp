/* A member named config reached through `->`. C's names `config` are renamed, as kpp's build configuration is the
   namespace `config` (config::debug), but not a member, which keeps its name wherever it is reached: through `->` with
   no call after it, the member was renamed and its declaration not (OpenSSL's hashtable.c, `new->config.ht_free_fn`),
   `new_->config_`, a member the struct does not have. */
#include <string.h>

typedef struct {
    int neighborhoods;
} HT_CONFIG;

struct ht_internal_st {
    HT_CONFIG config;
    int size;
};

static int make(struct ht_internal_st *new, const HT_CONFIG *conf)
{
    int config = 2; /* a local of the name, renamed */

    memcpy(&new->config, conf, sizeof(*conf));
    if (new->config.neighborhoods != 0)
        new->size = new->config.neighborhoods * config;
    return new->size;
}

int main(void)
{
    HT_CONFIG conf = { 4 };
    struct ht_internal_st table;

    return make(&table, &conf) == 8 && table.config.neighborhoods == 4 ? 0 : 1;
}
