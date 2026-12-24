#pragma once
// (Blender's BLI_string_utf8_symbols.hh and BLI_utildefines.hh, oneTBB's version.h)
#define STR_TRIANGLE "\xe2\x96\xb8" /* a triangle */
#define STR_QUOTE "\""
#define DEBUG_SUFFIX
#define STACK_ARRAY 32
#define STRINGIFY_ARG(x) "" #x
#define STRINGIFY_APPEND(a, b) "" a #b
#define STRINGIFY(x) STRINGIFY_APPEND("", x)
