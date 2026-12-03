/* For interop/gcc_overflow_builtins.kpp: inline functions that call GCC's overflow builtins, as SDL3's SDL_stdinc.h's
   SDL_size_mul_check_overflow_builtin and SDL_size_add_check_overflow_builtin do. */
#include <stddef.h>

static __inline int specSizeMulFits(size_t a, size_t b, size_t* ret)
{
  return __builtin_mul_overflow(a, b, ret) == 0;
}

static __inline int specSizeAddFits(size_t a, size_t b, size_t* ret)
{
  return __builtin_add_overflow(a, b, ret) == 0;
}

static __inline int specShortSum(int a, int b, short* ret)
{
  return __builtin_add_overflow(a, b, ret);
}
