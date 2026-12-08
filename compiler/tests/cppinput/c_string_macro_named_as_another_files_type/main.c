/* A macro of a string whose name another file of the program gives a type: OpenSSL's tls-provider.c `#define
   ALGORITHM "XOR"`, which it gives an OSSL_PARAM's `void *data` through a header's macro
   (`OSSL_PARAM_utf8_string(OSSL_CAPABILITY_TLS_GROUP_ALG, ALGORITHM, sizeof(ALGORITHM))`), where the library's
   property.c has `typedef struct { ... } ALGORITHM;`. The parse, which has one scope for the program, took the name
   for the type, so the converter wrote no cast of the string to the void*, as it writes for a macro of a name no other
   file has: "a pointer (const char*) does not convert to void* without a cast". A name of an expression that the
   parse takes for a type is a macro's of the file: a string, and a cast, whose type is the value's (FALLBACK, a
   pointer to const that a char * is given). */
#include <string.h>
#include "param.h"

#define NAME "xorgroup"
#define ALGORITHM "XOR"
typedef const char *label_t;
#define FALLBACK ((label_t)"fallback")

static const PARAM params[] = {
    PARAM_utf8_string("name", NAME, sizeof(NAME)),
    PARAM_utf8_string("alg", ALGORITHM, sizeof(ALGORITHM)),
};

int other_nid(void);

static char *fallback_name(void)
{
    char *name = FALLBACK;
    return name;
}

int main(void)
{
    if (strcmp((const char *)params[1].data, "XOR") != 0 || params[0].data_size != 9 || params[1].data_size != 4)
        return 1;
    if (strcmp(fallback_name(), "fallback") != 0 || other_nid() != 9)
        return 2;
    return 0;
}
