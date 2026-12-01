/* A library's function-like macros whose expansion defines functions, used at file scope: SDL_egl_c.h's
   `#define SDL_EGL_CreateContext_impl(BACKEND) SDL_GLContext BACKEND##_GLES_CreateContext(SDL_VideoDevice *_this,
   SDL_Window *window) { return SDL_EGL_CreateContext(_this, window->internal->egl_surface); }`, which its KMS/DRM and
   X11 drivers use (`SDL_EGL_CreateContext_impl(KMSDRM)`). A use is written out as C expands it before the conversion
   reads the file, so that its functions are converted as the code around them is: where they read the core's pointer
   to a struct that each driver defines, it is cast to the driver's struct (c_struct_each_driver_completes), and a void*
   given to an object pointer is cast. The conversion wrote the expansion's text as it was, which kpp refused (the
   core's struct has no members, a void* does not convert without a cast), and a use with a `;` after it "declares
   nothing". A macro with two definitions (here under #if) is expanded by the conversion as before, which knows the one
   a use reads, and so is a use whose argument C expands before it puts it in, where a macro it goes to stringizes it,
   and one where C leaves the macro's own name in the expansion. */
#include <stddef.h>
#include <string.h>
#include "core.h"

struct counter
{
  int count;
};

/* a file's own macro: a function and the function's name as a string */
#define DEFINE_GETTER(TYPE, NAME) \
  static TYPE *NAME(void *p)      \
  {                               \
    TYPE *typed = p;              \
    return typed;                 \
  }                               \
  static const char *NAME##_name(void) { return #NAME; }

DEFINE_GETTER(struct counter, /* the getter, of a void* */ as_counter)

/* the spaces of literals, the argument's and the body's, and the body's comments, kept */
#define DEFINE_TEXT(NAME, TEXT)  \
  static const char *NAME(void)  \
  {                              \
    /* the text, then more */    \
    return TEXT "  and  " "two"; \
  }

DEFINE_TEXT(text_of, "one  ")

/* the variadic arguments, of a use over two lines, and their spelling */
#define DEFINE_SUM(NAME, ...)                   \
  static int NAME(void)                         \
  {                                             \
    int values[] = {__VA_ARGS__};               \
    return values[0] + values[1] + values[2];   \
  }                                             \
  static const char *NAME##_text(void) { return #__VA_ARGS__; }

DEFINE_SUM(sum_of_three, 1,2,
           3)

#define SCALE_TWICE 0
#if SCALE_TWICE
#define DEFINE_SCALE(NAME) static int NAME(int x) { return x * 2; }
#else
#define DEFINE_SCALE(NAME) static int NAME(int x) { return x * 3; }
#endif

DEFINE_SCALE(scaled)

/* an argument that names a macro, which C expands before it puts it in, where the macro it goes to stringizes it */
#define LIMIT 12
#define STRING_OF(x) #x
#define DEFINE_NAMED(NAME, VALUE) static const char *NAME(void) { return STRING_OF(VALUE); }

DEFINE_NAMED(limit_text, LIMIT)

/* a macro named as a function, which its expansion calls: C leaves the name there as it is */
static int answer(void)
{
  return 42;
}

#define answer(NAME) static int NAME(void) { return answer() + 1; }

answer(answer_and_one)

int main(void)
{
  struct counter c = {4};
  Window a = {1, NULL};
  Window b = {2, NULL};
  if (!create_a(&a) || !create_b(&b))
    return 1;
  int good = as_counter(&c)->count == 4 && strcmp(as_counter_name(), "as_counter") == 0 && sum_of_three() == 6 &&
             strcmp(sum_of_three_text(), "1,2, 3") == 0 && strcmp(text_of(), "one    and  two") == 0 && scaled(2) == 6 &&
             count_a(&a) == 8 && count_b(&b) == 12;
  good = good && strcmp(limit_text(), "12") == 0 && answer_and_one() == 43;
  destroy_a(&a);
  destroy_b(&b);
  return good ? 0 : 1;
}
