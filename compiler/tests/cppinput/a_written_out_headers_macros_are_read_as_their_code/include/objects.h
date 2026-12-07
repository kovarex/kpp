/* A C library's object header, as Python's object.h is: its structs and functions, which kpp imports, and macros,
   which the import does not carry. */
#ifndef OBJECTS_H
#define OBJECTS_H

typedef struct Object
{
  long refcnt;
  long kind;
} Object;

typedef struct ObjectType
{
  Object ob_base;
  const char *name;
  long size;
} ObjectType;

static inline long object_kind(Object *object) { return object->kind; }
static inline long object_size(long n) { return n + 1; }

#define OBJECT_HEAD Object ob_base;
#define OBJECT_HEAD_INIT(kind) { 1, (kind) },
#define OBJECT_KIND(o) (((Object *)(o))->kind)
#define OBJECT_KIND_OF(o) object_kind((Object *)(o))
#define object_size(n) object_size((n) * 2)
#define OBJECT_SIZE_PLUS(n, m) (object_size(n) + (m))
#define RETURN_ZERO return 0
#define BEGIN_COUNTING { long _counted = 0;
#define END_COUNTING total += _counted; }

#endif
