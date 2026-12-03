/* void* and pointers to functions converted to each other as C compilers convert them, an extension of C that POSIX's
   dlsym needs (its void* is the function's address): SDL3's SDL_LoadFunction returns `dlsym(handle, name)` as its
   SDL_FunctionPointer, which its callers keep in a `void *` (`*addr = SDL_LoadFunction(handle, fn);`), SDL_qsort gives
   its comparison function to SDL_qsort_r as the `void *userdata`, and its gtk tray gives a function's name to
   g_signal_connect's `void *` handler, through a pointer. The conversion wrote them as they were, which kpp refuses
   ("a pointer (void*) does not convert to function_pointer without a cast"). A cast written stays. */
#include <stddef.h>

typedef void (*function_pointer)(void);
typedef int (*compare_function)(const void *a, const void *b);

static int compare_ints(const void *a, const void *b)
{
  return *(const int *)a - *(const int *)b;
}

static void *table[2];

static function_pointer load(int which)
{
  void *symbol = table[which];
  return symbol;
}

static int call_with(void *userdata, const void *a, const void *b)
{
  compare_function compare = userdata;
  return compare(a, b);
}

static int sort_two(int *values, compare_function compare)
{
  return call_with(compare, &values[0], &values[1]);
}

static void store(void **addr, int which)
{
  *addr = load(which);
}

struct callbacks
{
  function_pointer first;
  void *any;
  int (*connect)(void *handler, void *data);
};

static int connect_handler(void *handler, void *data)
{
  return handler == data;
}

int main(void)
{
  int values[2] = { 2, 1 };
  void *loaded = NULL;
  struct callbacks c;
  table[0] = (void *)compare_ints;
  table[1] = compare_ints;
  store(&loaded, 0);
  c.first = loaded;
  c.any = c.first;
  c.connect = connect_handler;
  return sort_two(values, (compare_function)c.any) > 0 && c.any == table[1] &&
         c.connect(&compare_ints, table[0]) ? 0 : 1;
}
