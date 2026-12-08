#ifndef T_H
#define T_H
#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define t_noreturn _Noreturn
#elif defined(__GNUC__)
#define t_noreturn __attribute__((noreturn))
#else
#define t_noreturn
#endif
#ifndef T_SUPPRESS
#if defined(__GNUC__)
#define T_DEPRECATED(since) __attribute__((deprecated("since " #since)))
#endif
#endif
#ifndef T_DEPRECATED
#define T_DEPRECATED(since) extern
#endif
#define T_DEPRECATEDIN_3_0 T_DEPRECATED(3.0)
struct rsa_st;
T_DEPRECATEDIN_3_0
struct rsa_st *get1(void);
T_DEPRECATEDIN_3_0
int set1(struct rsa_st *k);
T_DEPRECATEDIN_3_0
const struct rsa_st *get0(void);
t_noreturn void die(const char *m);
#endif
