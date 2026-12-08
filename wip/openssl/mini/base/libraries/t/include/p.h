#ifndef P_H
#define P_H
#include <stddef.h>
typedef struct { const char *key; int type; void *data; size_t size; size_t ret; } PARAM;
#define PARAM_UNMODIFIED ((size_t)-1)
#define TYPE_UINT 2
#define PARAM_DEFN(key, type, addr, sz) \
    { (key), (type), (addr), (sz), PARAM_UNMODIFIED }
#define PARAM_uint(key, addr)                              \
    PARAM_DEFN((key), TYPE_UINT, (addr), \
        sizeof(unsigned int))
#endif
