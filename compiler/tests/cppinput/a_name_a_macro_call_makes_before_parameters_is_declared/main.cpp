// cppinput: a function's name that a macro call makes, before its parameters: Cycles' BVH traversals, written in
// place twice (in-place-includes.txt), each named `bool BVH_FUNCTION_FULL_NAME(BVH)(KernelGlobals kg, ...)` from the
// BVH_FUNCTION_NAME its includer defines before its #include, through macros that paste names; the CPU kernel's
// KERNEL_FUNCTION_FULL_NAME; Blender's `static int UNUSED_FUNCTION(name)(...)`, GCC's unused attribute before a pasted
// name, and uv_parametrizer.cc's object-like UNUSED_FUNCTION_NO_SLIM, which names it; and the members of the wayland
// and dbus loaders' structs, pointers to functions, `struct wl_display *WL_DYN_FN(wl_display_connect)(const char
// *name);` where WL_DYN_FN(a) is `(*a)`. C++ reads the name the macros make; until 2026-12-14 the conversion's parse
// read the call as the name of a variable, then lost at its parameters ("expected ';' or function body", 130 of
// Blender's parse errors), and the function's body was left unconverted (a `break;` that ends a case, a `switch`'s
// braces as C++ writes them). Each such use is written out before the parse, as the configuration has the macros
// there, where its text is a name (in parentheses too, after a `*` there, with GCC's attributes before it) and `(`
// follows it, a call's arguments too.
#include "names.h"

#define FUNCTION_NAME first_intersect
#define EXTRA 0
#include "body.h"
#define FUNCTION_NAME second_intersect
#define EXTRA 1
#include "body.h"

struct Loader
{
  int DYN_FN(twice)(int value);
  int DYN_FN(negated)(int value);
};

static int twiceOf(int value) { return 2 * value; }
static int negatedOf(int value) { return -value; }

static int UNUSED_FUNCTION(spare)(int value) { return value + 1; }
static int UNUSED_FUNCTION_ALIAS(other)(int value) { return value + 2; }

int main()
{
  Loader loader = {twiceOf, negatedOf};
  if (first_intersect(1) != 2 || second_intersect(1) != 3 || BVH_first_intersect(5) != 10 || FULL_NAME_OF(BVH, second_intersect)(2) != 0)
    return 1;
  if (loader.twice(4) != 8 || loader.negated(3) != -3)
    return 2;
  if (UNUSED_spare(1) != 2 || UNUSED_other(1) != 3)
    return 3;
  return 0;
}
