/* Typedefs to which GCC's aligned attribute gives an alignment of their own, as glibc's pthread.h has
   `} __pthread_unwind_buf_t __attribute__ ((__aligned__));`, and typedefs to which GCC's mode attribute gives another
   size, as glibc's sys/types.h has `typedef int register_t __attribute__ ((__mode__ (__word__)));`
   (c_typedef_with_aligned_or_mode_attribute_is_not_imported.kpp). */
typedef int spec_aligned_int __attribute__((aligned(8)));
typedef struct { char c; } spec_aligned_struct __attribute__((aligned(16)));
typedef __attribute__((aligned(4))) short spec_aligned_short, spec_aligned_short_too;
typedef struct { char c; } spec_plain_struct, spec_aligned_later __attribute__((aligned(16)));
typedef int spec_word __attribute__ ((__mode__ (__word__)));
typedef unsigned int spec_byte __attribute__((mode(QI)));
