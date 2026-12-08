/* A function pointer member called through `->`, named as a macro the converter knows (the game's verify, Util.hpp's,
   whose argument is checked where asserts are): a call of the member, as the library has no macro of the name. OpenSSL's
   x509_vfy.c `return ctx->verify(ctx);`, X509_STORE_CTX's verify, was written `ctx->[&] { ... }()`. */
#include <stddef.h>

struct ctx_st {
    int (*verify)(struct ctx_st *ctx);
    int error;
};

static int check(struct ctx_st *ctx)
{
    return ctx->error == 0;
}

static int verify_chain(struct ctx_st *ctx)
{
    if (ctx->verify != NULL)
        return ctx->verify(ctx);
    return -1;
}

int main(void)
{
    struct ctx_st ctx;

    ctx.verify = check;
    ctx.error = 0;
    return verify_chain(&ctx) == 1 ? 0 : 1;
}
