/* Typedefs to which GCC's mode attribute gives the size their type has on every target kpp builds for, as clang's
   unwind.h has `typedef uintptr_t _Unwind_Word __attribute__((__mode__(__unwind_word__)));`
   (c_typedef_with_mode_of_its_own_size_is_imported.kpp). */
#include <stdint.h>
typedef uintptr_t spec_unwind_word __attribute__((__mode__(__unwind_word__)));
typedef intptr_t spec_unwind_sword __attribute__((__mode__(__unwind_word__)));
typedef unsigned long long spec_pointer_word __attribute__((__mode__(__pointer__)));
typedef int64_t spec_double_word __attribute__((mode(DI)));
static inline spec_unwind_word spec_all_ones(void) { return (spec_unwind_word)-1; }
