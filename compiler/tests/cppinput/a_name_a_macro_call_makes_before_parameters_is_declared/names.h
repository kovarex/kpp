#pragma once

// The macros of a pasted name, as Cycles' bvh/types.h has them.
#define NAME_JOIN(x, y) x##_##y
#define NAME_EVAL(x, y) NAME_JOIN(x, y)
#define FULL_NAME(prefix) NAME_EVAL(prefix, FUNCTION_NAME)
#define FULL_NAME_OF(prefix, name) NAME_JOIN(prefix, name)

// GCC's unused attribute before a pasted name, as Blender's BLI_utildefines.hh has it, and a macro that names it.
#define UNUSED_FUNCTION(x) __attribute__((__unused__)) UNUSED_##x
#define UNUSED_FUNCTION_ALIAS UNUSED_FUNCTION

// A pointer to a function, as the wayland loader's WL_DYN_FN.
#define DYN_FN(a) (*a)
