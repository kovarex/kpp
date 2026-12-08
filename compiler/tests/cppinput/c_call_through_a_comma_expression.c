/* A call whose callee is a comma expression, which calls the comma's right operand, its value in C: OpenSSL's radix
   tests generate their scripts with `#define OPGEN(n) (opgen_set_line(ctx, __FILE__, __LINE__), opgen_##n)` and
   `#define OP_PUSH_P(v) OPGEN(PUSH_P)(ctx, (v))`, which gives a string to opgen_PUSH_P's void*. The arguments convert
   as the function's parameters take them, as in a call of its name, and the call's value has its return type: the
   string got no cast ("a pointer (const char*) does not convert to void* without a cast"), nor did the void* that a
   char* is given. Through a macro whose body calls so, through a macro's use called, and written as it is. */
#include <string.h>

typedef struct gen_ctx_st {
    const char *cur_file;
    int cur_line;
    void *last;
} GEN_CTX;

static GEN_CTX gen;

static void opgen_set_line(GEN_CTX *ctx, const char *file, int line)
{
    ctx->cur_file = file;
    ctx->cur_line = line;
}

static void opgen_PUSH_P(GEN_CTX *ctx, void *p)
{
    ctx->last = p;
}

static void *opgen_LAST(GEN_CTX *ctx)
{
    return ctx->last;
}

#define OPGEN(n) (opgen_set_line(ctx, __FILE__, __LINE__), \
    opgen_##n)
#define OP_PUSH_P(v) OPGEN(PUSH_P)(ctx, (v))

int main(void)
{
    GEN_CTX *ctx = &gen;
    char *text;
    OP_PUSH_P("unseen");
    if (ctx->cur_line != 41 || strcmp(ctx->cur_file, "c_call_through_a_comma_expression.c") != 0)
        return 1;
    OPGEN(PUSH_P)(ctx, "seen");
    text = OPGEN(LAST)(ctx);
    if (strcmp(text, "seen") != 0 || ctx->cur_line != 45)
        return 2;
    (opgen_set_line(ctx, "here", 1), opgen_PUSH_P)(ctx, "written");
    text = (opgen_set_line(ctx, "there", 2), opgen_LAST)(ctx);
    return strcmp(text, "written") == 0 && ctx->cur_line == 2 ? 0 : 3;
}
