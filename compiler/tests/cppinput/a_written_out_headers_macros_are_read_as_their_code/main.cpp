// cppinput: the macros of a C header that kpp imports, which the import does not carry, given by a header of the
// conversion's own (overrides/expand-macros.txt, `written-out objects-macros.h`), are written out wherever the program
// uses them before the conversion reads it, as the preprocessor writes them, so that it reads their code: a struct's
// head (`OBJECT_HEAD`, also where another macro's text names it), the head of a static object's braces
// (`OBJECT_HEAD_INIT(7)`, the object its file's own), a return (`RETURN_ZERO`), a block two macros open and close, and
// a macro of its function's name inside another's arguments, which leaves that name as it is, as C does (11 where it
// was written out again, not 7). Blender's Python code is written so with Python's PyObject_HEAD,
// PyVarObject_HEAD_INIT, Py_RETURN_NONE, Py_BEGIN_ALLOW_THREADS and Py_TYPE, which the conversion's parse read as
// names: it lost the declarations around them.
#include "objects.h"

#define VECTOR_MEMBERS(_data) \
  OBJECT_HEAD \
  float *_data; \
  int size

struct Vector
{
  VECTOR_MEMBERS(values);
};

struct Counter
{
  OBJECT_HEAD
  int count;
};

static ObjectType counter_type = {
    OBJECT_HEAD_INIT(7)
    "counter",
    sizeof(Counter),
};

static long vector_kind(Vector *vector)
{
  if (!vector)
    RETURN_ZERO;
  return OBJECT_KIND(
             vector) +
         vector->size;
}

int main()
{
  float data[2] = {1, 2};
  Vector vector;
  vector.ob_base.refcnt = 1;
  vector.ob_base.kind = 40;
  vector.values = data;
  vector.size = 2;
  Counter counter;
  counter.ob_base.kind = 3;
  counter.count = 1;
  long total = vector_kind(&vector) + vector_kind(nullptr) + OBJECT_KIND_OF(&counter) + counter.count;
  BEGIN_COUNTING
  _counted = OBJECT_SIZE_PLUS(object_size(1), 0) + OBJECT_KIND(&counter_type);
  END_COUNTING
  return total == 46 + 7 + 7 && counter_type.size == sizeof(Counter) ? 0 : 1;
}
