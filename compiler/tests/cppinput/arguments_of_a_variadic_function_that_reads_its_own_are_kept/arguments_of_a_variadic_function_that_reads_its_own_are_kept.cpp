// A C-variadic function whose last named parameter is a name, not a format, or a format it reads itself: every argument
// after it stays, whatever conversions the literal there has (Blender's `GPU_link(mat, "node_output_material_surface",
// in[0].link, &outlink_surface)`, whose links were dropped as arguments no printf format reads, silently). An argument no
// conversion of a printf format reads stays too: C++ evaluates it.
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include "material.h"

bool linkNodes(Material* material, const char* name, ...)
{
  va_list args;
  va_start(args, name);
  int from = va_arg(args, int);
  int* to = va_arg(args, int*);
  va_end(args);
  *to = from + int(strlen(name));
  ++material->links;
  return true;
}

static int sum(const char* kinds, ...)
{
  va_list args;
  va_start(args, kinds);
  int total = 0;
  for (; *kinds; ++kinds)
    total += *kinds == 'i' ? va_arg(args, int) : int(va_arg(args, double));
  va_end(args);
  return total;
}

static int calls = 0;
static int counted() { return ++calls; }

int main()
{
  Material material = {0};
  int to = 0;
  linkNodes(&material, "surface", 5, &to);
  int kept = to;
  linkNodes(&material, "%d%%", 7, &to);
  char text[32];
  snprintf(text, sizeof(text), "%d", 3, counted());
  return kept == 12 && to == 11 && material.links == 2 && sum("idi", 1, 2.5, 3) == 6 && calls == 1 && !strcmp(text, "3") ? 0 : 1;
}
