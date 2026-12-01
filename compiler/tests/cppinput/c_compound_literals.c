/* A compound literal, `(T){...}`, is a value of T, which kpp writes `T{...}`: SDL's `return (VkComponentMapping){...};`
   and `X11_XSyncCreateCounter(display, (XSyncValue){0, 0})`, which the parse read as a parenthesised name before a
   block ("expected ';' after return"). An elaborated name loses its `struct`, as `struct Point{` would define one, and
   the braces convert as an initializer's: a double for an int member is cast, as C converts it. */
#include <string.h>

typedef struct
{
  int r, g, b, a;
} Mapping;

struct Point
{
  int x, y;
};

typedef struct
{
  int lo, hi;
} Value;

static Mapping swizzle(int f)
{
  if (f == 1)
    return (Mapping){1, 2, 3, 4};
  return (Mapping){
    4,
    3,
    2,
    1,
  };
}

static int sum(struct Point p)
{
  return p.x + p.y;
}

static int span(Value v, int scale)
{
  return (v.hi - v.lo) * scale;
}

int main(void)
{
  Mapping m = swizzle(1);
  struct Point p = (struct Point){5, 6};
  int x = (struct Point){2.5, 3}.x;
  int total = m.r + sum((struct Point){1, 2}) + sum(p) + swizzle(0).r + span((Value){0, 0}, 2) + span((Value){.hi = 3}, 1);
  return total + x - 24;
}
