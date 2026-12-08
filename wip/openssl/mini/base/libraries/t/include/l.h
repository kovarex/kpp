#ifndef L_H
#define L_H
#define DEFINE_F(name)                         \
    static int name##_f(int x)                 \
    {                                          \
        if (x == 0)                            \
            return 1;                          \
        /*                                     \
         * let's be optimistic here.           \
         */                                    \
        x += 2;                                \
        return x;                              \
    }                                          \
    struct name##_st
#endif
