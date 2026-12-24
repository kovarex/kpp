// A header's macro constant that a macro passes on to one that stringizes or pastes it (the two-level idioms
// `#define XSTR(x) STR(x)`, `#define XCAT(a, b) CAT(a, b)`) is its text there, as C expands an argument that a macro
// passes on before the other one stringizes or pastes it (C11 6.10.3.1): Blender's bpy_props.cc reports `"(size=%d)
// must be between 1 and " STRINGIFY(PYRNA_STACK_ARRAY)`, 32. Until 2026-12-14 the conversion expanded only the file's
// own constants there, and a header's stayed its name, "VERSION_MAJOR" for "2" and levelVERSION_MAJOR for level2.
// Before the #include of the header that defines it, the name stays, as C has no macro of it there; a name of no macro
// stays. A text on the line after its #define's name has no white space before it: `XSTR((MASK & 3))` is "(((2 * 8) |
// 1) & 3)" (until 2026-12-14 the conversion's was "( ((2 * 8) | 1) & 3)").
#include <cstdio>
#include <cstring>
#include "stringize.h"

static const char *before = XSTR(VERSION_MAJOR);

#include "version.h"

static int level2 = 20;
static int levelVERSION_MAJOR = 99;

int main()
{
  const char *major = XSTR(VERSION_MAJOR);
  const char *limit = XSTR(LIMIT);
  const char *mask = XSTR((MASK & 3));
  const char *word = XSTR(plain);
  int level = XCAT(level, VERSION_MAJOR);
  printf("%s %s %s %s %s %d\n", before, major, limit, mask, word, level);
  bool same = strcmp(before, "VERSION_MAJOR") == 0 && strcmp(major, "2") == 0 && strcmp(limit, "(2 * 8)") == 0 &&
              strcmp(mask, "(((2 * 8) | 1) & 3)") == 0 && strcmp(word, "plain") == 0;
  return same && level == 20 ? 0 : 1;
}
