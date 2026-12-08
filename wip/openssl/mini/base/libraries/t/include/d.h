#ifndef D_H
#define D_H
#define MAKE_FUNC(type, name, args) \
    typedef type (FUNC_##name##_fn)args; \
    static __attribute__((unused)) inline FUNC_##name##_fn *FUNC_##name(void (*f)(void)) \
    { \
        return (FUNC_##name##_fn *)f; \
    }
MAKE_FUNC(int, get_params, (int *params))
MAKE_FUNC(void *, newctx, (void *provctx))
int core_get(int *params);
#endif
