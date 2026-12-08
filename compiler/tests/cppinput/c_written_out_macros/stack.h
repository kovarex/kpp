/* A type where a declaration's stands, as OpenSSL's safestack.h's STACK_OF, and a macro that defines a stack and a
   function of it, whose body names STACK_OF again: written out at each use (written-out-macros.txt), the conversion
   reads the struct and the function, where the parse read `STACK_OF(ITEM) *top;` as a call. A branch the build leaves
   out (undefined.txt: NO_STACKS) defines STACK_OF too, which C never reads. */
#ifndef STACK_H
#define STACK_H

#ifdef NO_STACKS
# define STACK_OF(type) void
#else
# define STACK_OF(type) struct stack_st_##type
#endif
#define DEFINE_STACK_OF(type) \
    STACK_OF(type) { type *items[4]; int count; }; \
    static int sk_##type##_push(STACK_OF(type) *sk, type *item) \
    { \
        if (sk->count == 4) \
            return 0; \
        sk->items[sk->count++] = item; \
        return sk->count; \
    }
#define LAST_OF(type) STACK_OF(type) *

#endif
