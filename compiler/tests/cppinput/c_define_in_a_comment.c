/* A #define inside a comment defines nothing: SDL_begin_code.h keeps MSVC's SDL_MALLOC in a `/** FIXME` block under
   GCC's, and the converter read it as a second definition, so it did not read the taken one, an attribute, as
   nothing, and SDL_calloc's declaration after it did not parse ("the declaration declares nothing"). */
#include <stdlib.h>

#define LIB_MALLOC __attribute__((malloc))
/** FIXME
#define LIB_MALLOC __declspec(allocator) __declspec(restrict)
**/
#define LIB_ALLOC_SIZE2(p1, p2) __attribute__((alloc_size(p1, p2)))

extern LIB_MALLOC LIB_ALLOC_SIZE2(1, 2) void *lib_calloc(size_t count, size_t size);

void *lib_calloc(size_t count, size_t size)
{
  return calloc(count, size);
}

int main(void)
{
  int *values = (int *)lib_calloc(4, sizeof(int));
  int sum = values[0] + values[3];
  free(values);
  return sum;
}
