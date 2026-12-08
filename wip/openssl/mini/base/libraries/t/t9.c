#include <stdlib.h>
typedef void free_key_fn(void *);
static free_key_fn *t9_f = free;
void t9_use(void *p) { t9_f(p); }
