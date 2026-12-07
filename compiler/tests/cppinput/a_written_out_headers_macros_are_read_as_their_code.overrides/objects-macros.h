/* objects.h's macros, as it defines them. */
#define OBJECT_HEAD Object ob_base;
#define OBJECT_HEAD_INIT(kind) { 1, (kind) },
#define OBJECT_KIND(o) (((Object *)(o))->kind)
#define OBJECT_KIND_OF(o) object_kind((Object *)(o))
#define object_size(n) object_size((n) * 2)
#define OBJECT_SIZE_PLUS(n, m) (object_size(n) + (m))
#define RETURN_ZERO return 0
#define BEGIN_COUNTING { long _counted = 0;
#define END_COUNTING total += _counted; }
