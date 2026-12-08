/* A C file's own object-like macros, written out at their uses, that pass the system header's NULL, `((void *)0)`,
   which the conversion writes nullptr, to a function-like macro: OpenSSL's dsa_sig.c `#define
   DSA_COMMON_SETTABLE_CTX_PARAMS OSSL_PARAM_uint(OSSL_SIGNATURE_PARAM_NONCE_TYPE, NULL), ... OSSL_PARAM_END`, the last
   rows of its tables. The marks the function-like macro put around the argument it rewrote went into the code,
   `(\x04(nullptr)\x05)`, which no lexer reads: in a macro defined once (COMMON_PARAMS) and in one defined again after
   an #undef (LAST). A header's (params.h's PARAM_DEFAULTS) was written right already. */
#include "params.h"

#define COMMON_PARAMS                         \
    PARAM_uint("nonce-type", NULL),           \
        PARAM_END

static const PARAM table[] = {
    PARAM_uint("digest", NULL),
    COMMON_PARAMS
};

static const PARAM defaults[] = {
    PARAM_DEFAULTS
};

#define LAST PARAM_ptr("first", NULL)
static const PARAM first[] = { LAST, PARAM_END };
#undef LAST
#define LAST PARAM_ptr("second", NULL)
static const PARAM second[] = { LAST, PARAM_END };

int main(void)
{
    if (sizeof(table) / sizeof(table[0]) != 3 || table[1].data != NULL || table[1].size != sizeof(unsigned int) || table[2].key != NULL)
        return 1;
    if (defaults[0].type != PARAM_POINTER || defaults[0].data != NULL || defaults[1].key != NULL)
        return 2;
    if (first[0].key[0] != 'f' || second[0].key[0] != 's' || first[0].data != NULL || second[0].data != NULL)
        return 3;
    return 0;
}
