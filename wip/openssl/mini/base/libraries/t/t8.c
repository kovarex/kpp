#include <stdlib.h>
typedef void free_key_fn(void *);
#define dh_free (free_key_fn *)free
struct desc { free_key_fn *free_key; };
#define MAKE(name) static const struct desc name##_desc = { dh_free };
MAKE(dh)
void t8_use(void *p) { dh_desc.free_key(p); }
