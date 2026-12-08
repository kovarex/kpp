/* OpenSSL's params.h, cut to a parameter table's macros: each row is a function-like macro's braces, and PARAM_END
   closes the table. */
#include <stddef.h>

typedef struct param_st
{
    const char *key;
    unsigned int type;
    void *data;
    size_t size;
} PARAM;

#define PARAM_UNSIGNED 2
#define PARAM_POINTER 3
#define PARAM_DEFN(key, type, addr, sz) { (key), (type), (addr), (sz) }
#define PARAM_uint(key, addr) PARAM_DEFN((key), PARAM_UNSIGNED, (addr), sizeof(unsigned int))
#define PARAM_ptr(key, addr) PARAM_DEFN((key), PARAM_POINTER, (addr), sizeof(void *))
#define PARAM_END { NULL, 0, NULL, 0 }

#define PARAM_DEFAULTS PARAM_ptr("defaults", NULL), PARAM_END
