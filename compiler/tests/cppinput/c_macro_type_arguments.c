/* A macro's argument may be a type, which C pastes where the macro names it: SDL_stdinc.h's
   `#define SDL_stack_alloc(type, count) (type*)alloca(sizeof(type)*(count))` in SDL_gpu_vulkan.c's
   `SDL_stack_alloc(const char *, n)`, and `#define SDL_static_cast(type, expression) ((type)(expression))` in
   SDL_memset.c's `SDL_static_cast(Uint32 *, dst)`. The parse read `const` as an expression's keyword ("unexpected
   keyword in expression"), and `Uint32 *` as a multiplication without its right operand ("expected expression"). */
#include <stdlib.h>
#include <string.h>

typedef unsigned int Uint32;

#define HEAP_ALLOC(type, count) (type *)malloc(sizeof(type) * (count))
#define STATIC_CAST(type, expression) ((type)(expression))

static Uint32 fill(void *dst, Uint32 value, size_t count)
{
  Uint32 *p = STATIC_CAST(Uint32 *, dst);
  size_t i;
  for (i = 0; i < count; ++i)
    p[i] = value;
  return STATIC_CAST(Uint32, count);
}

int main(void)
{
  const char **names = HEAP_ALLOC(const char *, 3);
  Uint32 *cells = HEAP_ALLOC(Uint32, 4);
  volatile int *flags = HEAP_ALLOC(volatile int, 2);
  int result;
  names[0] = "a";
  names[1] = "bc";
  names[2] = STATIC_CAST(const char *, "def");
  flags[0] = 1;
  flags[1] = 2;
  result = (int)fill(cells, 7, 4) + (int)cells[3] - 11 + (int)strlen(names[2]) - 3 + flags[0] + flags[1] - 3;
  free(names);
  free(cells);
  free((void *)flags);
  return result;
}
