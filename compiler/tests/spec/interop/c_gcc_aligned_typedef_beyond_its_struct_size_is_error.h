/* For interop/c_gcc_aligned_typedef_beyond_its_struct_size_is_error.kpp: typedefs to which GCC's aligned attribute gives
   an alignment of their own that no class has with their struct's members: beyond the struct's size, which C keeps (24
   bytes aligned to 32; glibc's pthread.h has `} __pthread_unwind_buf_t __attribute__ ((__aligned__));`, 104 bytes
   aligned to 16), below the struct's own alignment (8 lowered to 4), and on a typedef's second name, of a struct
   without a tag (2 bytes aligned to 8). */
typedef __attribute__((aligned(32))) struct SpecTriple { long long a, b, c; } SpecAlignedTriple;
typedef __attribute__((aligned(4))) struct SpecWide { long long a; } SpecLoweredWide;
typedef struct { short s; } SpecPlainShort, SpecAlignedLater __attribute__((aligned(8)));
