/* For interop/c_static_initializer_in_braces_is_a_constant_of_its_type.kpp: static initializers in braces, each named
   for its type as POSIX names pthread.h's (PTHREAD_ONCE_INIT pthread_once_t's): FreeBSD's PTHREAD_ONCE_INIT is
   `{ PTHREAD_NEEDS_INIT, NULL }`; a value of an enum, a negative and a floating one, a comma after the last. */
#include <stddef.h>
#define SPEC_NEEDS_INIT 0
#define SPEC_DONE 2
enum spec_kind { SPEC_PLAIN, SPEC_RECURSIVE };
typedef struct spec_once { int state; void* mutex; } spec_once_t;
#define SPEC_ONCE_INIT { SPEC_NEEDS_INIT, NULL }
typedef struct spec_lock { enum spec_kind kind; long owner; double weight; const char* name; } spec_lock_t;
#define SPEC_LOCK_INITIALIZER { SPEC_RECURSIVE, -1, 0.5, NULL, }
