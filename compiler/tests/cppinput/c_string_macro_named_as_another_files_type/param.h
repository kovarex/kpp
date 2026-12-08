/* (a header's macros that write a parameter, as OpenSSL's params.h's OSSL_PARAM_utf8_string) */
#ifndef PARAM_H
#define PARAM_H
#include <stddef.h>
typedef struct param_st {
    const char *key;
    unsigned int data_type;
    void *data;
    size_t data_size;
} PARAM;
#define PARAM_DEFN(key, type, addr, sz) { (key), (type), (addr), (sz) }
#define PARAM_utf8_string(key, addr, sz) PARAM_DEFN((key), 4, (addr), sz)
#endif
