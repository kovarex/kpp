#include <stddef.h>
#include "include/d.h"
#define IMPLEMENT(alg, bits) \
static FUNC_get_params_fn alg##_##bits##_get_params; \
static int alg##_##bits##_get_params(int *params) \
{ \
    return params[0] + bits; \
} \
static FUNC_newctx_fn alg##_##bits##_newctx; \
static void *alg##_##bits##_newctx(void *provctx) \
{ \
    return bits > 128 ? provctx : NULL; \
}
IMPLEMENT(aes, 128)
IMPLEMENT(aes, 256)
FUNC_get_params_fn core_get;
static FUNC_newctx_fn hand_newctx;
static void *hand_newctx(void *provctx) { return provctx; }
int t5_use(int *p) { return aes_128_get_params(p) + aes_256_get_params(p) + core_get(p) + (aes_128_newctx(p) == hand_newctx(p)); }
