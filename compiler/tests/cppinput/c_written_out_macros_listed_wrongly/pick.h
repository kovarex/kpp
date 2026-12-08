/* PICK two ways, by a name the build neither defines nor leaves undefined: which one C reads is not known */
#ifdef FAST_PICK
# define PICK(x) ((x) + 1)
#else
# define PICK(x) ((x) + 2)
#endif
