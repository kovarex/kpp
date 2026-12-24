/* For interop/c_constant_of_0_for_a_pointer_is_an_error.kpp and its _warnings_mode: macros of the integer 0 that C code
   gives to pointers and to integers alike, as zlib.h's Z_NULL and X.h's None. */
#define KPP_SPEC_NULL 0
#define KPP_SPEC_NONE 0L
#define KPP_SPEC_ONE 1
struct kpp_spec_stream { void* (*allocate)(void*, unsigned); void* opaque; long window; };
static inline int kpp_spec_given(const char* name) { return name ? 1 : 0; }
