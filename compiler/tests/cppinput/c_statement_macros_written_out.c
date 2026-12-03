/* A library's function-like macros used as statements: SDL_gpu_vulkan.c's TRACK_RESOURCE, whose body is a loop and the
   statements that grow an array with `commandBuffer->array = SDL_realloc(...)`; SDL_x11window.c's CHECK_WINDOW_DATA,
   whose `return SDL_SetError(...)` returns a bool from a function returning an enumeration; SDL_gtk.c's SDL_GTK_SYM,
   whose body is a use of SDL_GTK_SYM2, whose body starts with a use of SDL_GTK_SYM2_OPTIONAL, an assignment of a void*
   to a function pointer that gives a void* to an opaque struct's pointer; SDL_qsort.c's PreInsertion, which assigns a
   void* to a char*. A use is written out as C expands it before the conversion reads the file, so that the conversion
   converts it as the code around it: the void* is cast where it is assigned or given, the int where it is returned. The
   conversion wrote such a use as its expansion's text, which kpp refused ("a pointer (void*) does not convert to
   Buffer** without a cast"). The comments between a use's arguments are written once, before it. A macro whose
   definition at a use an #if chooses, one that names itself, a do/while statement and a use whose argument C expands
   before it puts it in, where a macro it goes to stringizes it, stay uses, which the conversion expands as before. */
#include <stdlib.h>
#include <string.h>

typedef struct Handle Handle;

static int lookups = 0;

static void *lookup(Handle *library, const char *name)
{
  ++lookups;
  return library && strlen(name) == 5 ? (void *)library : NULL;
}

struct Buffer
{
  int refs;
};

struct List
{
  struct Buffer **items;
  int count, capacity;
};

/* a loop that returns, the array grown by realloc, and a use over lines with comments among its arguments */
#define TRACK(resource, type, array, count, capacity)                  \
  for (int i = list->count - 1; i >= 0; i -= 1) {                      \
    if (list->array[i] == resource) {                                  \
      return;                                                          \
    }                                                                  \
  }                                                                    \
  if (list->count == list->capacity) {                                 \
    list->capacity += 1;                                               \
    list->array = realloc(list->array, list->capacity * sizeof(type)); \
  }                                                                    \
  list->array[list->count] = resource;                                 \
  list->count += 1;                                                    \
  resource->refs += 1

static void track(struct List *list, struct Buffer *buffer)
{
  TRACK(
      buffer,          /* the resource */
      struct Buffer *, // its type
      items,
      count,
      capacity);
}

typedef enum Result
{
  RESULT_FAILED,
  RESULT_DONE
} Result;

static int set_error(const char *message)
{
  return message[0] == '-';
}

/* an int returned from a function returning an enumeration */
#define CHECK_LIST(list)            \
  if (!list) {                      \
    return set_error("no list");    \
  }

static Result count_of(struct List *list, int *count)
{
  CHECK_LIST(list);
  *count = list->count;
  return RESULT_DONE;
}

struct Functions
{
  int (*get)(void);
  void (*put)(int);
};

struct Context
{
  struct Functions f;
};

/* through two macros, the name pasted and spelled as a string */
#define SYM2_OPTIONAL(ctx, lib, sub, fn, sym) ctx.sub.fn = (void *)lookup(lib, #sym)
#define SYM2(ctx, lib, sub, fn, sym)    \
  SYM2_OPTIONAL(ctx, lib, sub, fn, sym); \
  if (!ctx.sub.fn) {                    \
    return 0;                           \
  }
#define SYM(ctx, lib, sub, fn) SYM2(ctx, lib, sub, fn, sub##_##fn)

static struct Context context;

static int load(void *library)
{
  SYM(context, library, f, get);
  SYM(context, library, f, put);
  return 1;
}

/* a void* assigned to a char*, and a macro given as an argument, used where an if's statement stands */
#define SWAP(a, b) { char t = *(a); *(a) = *(b); *(b) = t; }
#define SMALLEST_FIRST(swapper, n)    \
  first = base;                       \
  last = first + (n) - 1;             \
  while (last != base) {              \
    if (*first > *last) first = last; \
    last -= 1;                        \
  }                                   \
  if (first != base) swapper(first, (char *)base);

static void smallest_first(void *base, int n)
{
  char *first, *last;
  SMALLEST_FIRST(SWAP, n);
}

/* after else and in a case */
#define SET_TWO(x) { x = 1; x += 1; }

static int classify(int v)
{
  int r = 0;
  switch (v)
  {
    case 1:
      SET_TWO(r);
      break;
    default:
      if (v > 5)
        r = 9;
      else
        SET_TWO(r);
  }
  return r;
}

/* stay uses: a definition an #if chooses, a do/while statement, a macro that names itself, and a use whose argument C
   expands before it puts it in, where a macro it goes to stringizes it */
#define FAST 1
#if FAST
#define BUMP(x) x += 2;
#else
#define BUMP(x) x += 1;
#endif
#define CLEAR(p) do { memset((p), 0, sizeof(*(p))); } while (0)

static int total = 0;

static int twice(int x)
{
  return 2 * x;
}

#define twice(x) { total += twice(x); }
#define STRING_OF(x) #x
#define LIMIT 12
#define NAME_INTO(buffer, x) strcpy(buffer, STRING_OF(x));

int main(void)
{
  struct List list = {NULL, 0, 0};
  struct Buffer a = {0}, b = {0};
  track(&list, &a);
  track(&list, &b);
  track(&list, &a);
  int count = 0;
  int good = list.count == 2 && list.capacity == 2 && a.refs == 1 && b.refs == 1;
  good = good && count_of(NULL, &count) == RESULT_FAILED && count_of(&list, &count) == RESULT_DONE && count == 2;
  good = good && load(NULL) == 0 && lookups == 1;
  static char library[1];
  good = good && load(library) == 1 && lookups == 3 && context.f.get != NULL && context.f.put != NULL;
  char letters[] = "dcab";
  smallest_first(letters, 4);
  good = good && letters[0] == 'a' && classify(1) == 2 && classify(3) == 2 && classify(7) == 9;
  int n = 0;
  BUMP(n);
  struct Buffer c = {5};
  CLEAR(&c);
  twice(3);
  char name[8];
  NAME_INTO(name, LIMIT);
  good = good && n == 2 && c.refs == 0 && total == 6 && strcmp(name, "12") == 0;
  free(list.items);
  return good ? 0 : 1;
}
