#ifndef CORE_H
#define CORE_H

typedef int encode_fn(void *ctx, int x);

/* (a function type that a macro makes, as core_dispatch.h's OSSL_CORE_MAKE_FUNC) */
#define MAKE_FUNC(type, name, args) typedef type(name##_fn) args;
MAKE_FUNC(int, bio_new, (int x))

int rsa_run(int x);
int dsa_run(int x);
int core_run(int x);
int legacy_init(int x);

#endif
