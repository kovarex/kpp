/* A void* member that a function-like macro's body reads from its argument, given to a pointer of another type:
   libpng's `#define png_control_jmp_buf(pc) ((pc)->error_buf)`, its C build's, in
   `longjmp(png_control_jmp_buf(image->opaque), 1)` (pngerror.c's png_safe_error), whose void* C converts to longjmp's
   jmp_buf. The conversion writes the macro out at its uses and reads each as a call of a function it does not know, so
   it gave the argument no cast, which kpp asks for ("a pointer (void*) does not convert to ... without a cast"); the
   call is now typed by the member its body names, through `->` and `.`, the argument in parentheses or not
   (cMacroMemberType). */
#include <stddef.h>

typedef struct
{
  int values[4];
} buffer_t;

typedef struct
{
  void* buffer;
  struct
  {
    void* buffer;
  } inner;
} control;

#define control_buffer(pc) ((pc)->buffer)
#define inner_buffer(pc) (pc->inner.buffer)
#define control_of(c) ((c).buffer)

static int first(buffer_t* b)
{
  return b->values[0];
}

static int last(const buffer_t* b)
{
  return b->values[3];
}

int main(void)
{
  buffer_t one = {{1, 2, 3, 4}};
  buffer_t two = {{5, 6, 7, 8}};
  control c;
  control* pc = &c;
  c.buffer = &one;
  c.inner.buffer = &two;
  buffer_t* given = control_buffer(pc);
  if (first(control_buffer(pc)) != 1 || last(inner_buffer(pc)) != 8 || first(control_of(c)) != 1 || given != &one)
    return 1;
  return 0;
}
