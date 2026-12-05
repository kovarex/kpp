/* For interop/c_gcc_returns_twice_attribute.kpp: glibc's _setjmp under a name no compiler knows, which GCC's
   returns_twice attribute alone says returns twice, as MinGW-w64's setjmp.h says it of _setjmp (the UCRT's
   __intrinsic_setjmpex) and glibc's pthread.h of __sigsetjmp_cancel. */
#include <setjmp.h>
extern int kpp_spec_save(struct __jmp_buf_tag env[1]) __asm__("_setjmp") __attribute__((__returns_twice__));
