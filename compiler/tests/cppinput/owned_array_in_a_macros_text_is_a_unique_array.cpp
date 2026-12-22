// `std::unique_ptr<T[]>`, `std::make_unique<T[]>` and `std::make_unique_for_overwrite<T[]>` in a macro's text are the
// library's UniqueArray and what makes one, as in a file's own text. (OpenImageIO's OIIO_ALLOCATE_STACK_OR_HEAP: until
// 2026-12-22 each use declared a std::UniquePtr<u8[]>, whose reset takes no array.)
#include <memory>

#define ALLOCATE(var, T, size)       \
  std::unique_ptr<T[]> var##_heap;   \
  if (size > 4)                      \
    var##_heap.reset(new T[size]);   \
  else                               \
    var##_heap = std::make_unique< T [] >(size); \
  T* var = var##_heap.get()

#define UNSET(var, T, size) auto var = std::make_unique_for_overwrite<T[]>(size)
#define ONE(var, T, value) std::unique_ptr<T> var = std::make_unique<T>(value)

int main()
{
  int sum = 0;
  {
    ALLOCATE(few, int, 3);
    ALLOCATE(many, unsigned char, 5);
    UNSET(unset, short, 2);
    ONE(one, int, 7);
    for (int i = 0; i < 5; ++i)
      many[i] = (unsigned char)i;
    unset[0] = 4;
    unset[1] = 5;
    sum = few[0] + few[2] + many[4] + unset[0] + unset[1] + *one;
  }
  return sum == 20 ? 0 : 1;
}
