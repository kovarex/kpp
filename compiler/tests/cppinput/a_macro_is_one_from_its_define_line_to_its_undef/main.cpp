// cppinput: an object-like macro of a value begins no parameter, so `Size edge(EDGE);` is an object, but only where C++ has
// it defined: from its #define line to the #undef, and in the headers that an #include line between them reads. A source
// file that defines T below its #include lines (Blender's mball_tessellate.cc, `#define T 3`) made the T of each template
// of the headers above it a macro, `T *pointer` an argument, and the functions were lost: "expected ')' (at 'pointer')".
#include "span.h"
#include "sides.h"
#include "edge.h"

#define T 3 /* the top */
#define B (T + 1)

static int corner(int side) { return side == T ? 30 : side == B ? 40 : 0; }

int main()
{
  int values[2];
  Span<int> span;
  span.assign(values, 2);
  span.fill(corner(T));
  int first = values[0], second = values[1], third = clamped(corner(B), 35);
  printf("%d %d %d\n", first, second, third);
  int own = limits();
  printf("%d %d\n", edge.value, own);
  return 0;
}
