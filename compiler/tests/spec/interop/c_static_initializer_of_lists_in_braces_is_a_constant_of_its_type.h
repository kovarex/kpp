/* For interop/c_static_initializer_of_lists_in_braces_is_a_constant_of_its_type.kpp: static initializers whose values
   are lists in braces of their own, each named for its type as POSIX names pthread.h's: glibc's PTHREAD_MUTEX_INITIALIZER,
   `{ { __PTHREAD_MUTEX_INITIALIZER (PTHREAD_MUTEX_TIMED_NP) } }` (a union's first member, a struct ending in a struct of
   two pointers, its values from a function-like macro: NULL expanded); macOS's, a signature and an array, `{0x32AAABA7,
   {0}}`; an anonymous union's first member and an array with a comma after its last value; and values with no braces of
   their own, which fill the members inside members in order, as C reads them. */
#include <stddef.h>
enum { SPEC_MUTEX_TIMED, SPEC_MUTEX_RECURSIVE };
typedef struct spec_list { struct spec_list* prev; struct spec_list* next; } spec_list_t;
struct spec_mutex_s { int lock; unsigned int count; int owner; unsigned int users; int kind; short spins; short elision; spec_list_t list; };
typedef union { struct spec_mutex_s data; char size[40]; long align; } spec_mutex_t;
#define __SPEC_MUTEX_INITIALIZER(kind) 0, 0, -1, 0, kind, 3, 0, { 0, NULL }
#define SPEC_MUTEX_INITIALIZER { { __SPEC_MUTEX_INITIALIZER (SPEC_MUTEX_RECURSIVE) } }
typedef struct { long sig; char opaque[8]; } spec_cond_t;
#define SPEC_COND_INITIALIZER {0x3CB0B1BB, {0}}
typedef struct { union { unsigned long long wseq; struct { unsigned low, high; } wseq32; }; unsigned refs[2]; double weight; } spec_rwlock_t;
#define SPEC_RWLOCK_INITIALIZER { {7}, {1, 2,}, 0.5 }
typedef struct { int pair[2]; int last; } spec_barrier_t;
#define SPEC_BARRIER_INITIALIZER { 1, 2, 3 }
