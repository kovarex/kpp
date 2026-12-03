/* Object-like macros whose bodies cast an integer to void*, as glibc's sys/mman.h has `#define MAP_FAILED ((void *)
   -1)` and dlfcn.h `#define RTLD_NEXT ((void *) -1l)` (c_macro_casts_to_void_pointers.kpp). */
#define SPEC_FAILED ((void *) -1)
#define SPEC_NEXT ((void *) -1l)
#define SPEC_DEFAULT ((void *) 0)
#define SPEC_TWO (void*)2
static inline void* spec_fails(void) { return SPEC_FAILED; }
