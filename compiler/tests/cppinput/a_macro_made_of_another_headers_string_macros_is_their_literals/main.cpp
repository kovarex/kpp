// A macro that is another header's string macro by a name of its own, or literals by the macros of other headers, is those
// literals, as one made of its own file's macros is: beside another literal only a literal stands. Blender's
// UI_interface_c.hh has `#define UI_MENU_ARROW_SEP BLI_STR_UTF8_BLACK_RIGHT_POINTING_SMALL_TRIANGLE`, bpy_props.cc a text
// with `STRINGIFY(PYRNA_STACK_ARRAY)`, a name of a number in two more headers, and oneTBB's load_tbbbind.h `#define
// LIBRARY_EXTENSION __TBB_STRING(.so.3)`: until 2026-12-22 the names stood there, "a name next to a string literal".
#include "interface.h"
#include <cstdio>
#include <cstring>

#define SIZE_DOC "Vector dimensions in [1, " STRINGIFY(NAMED_ARRAY) "]. " \
  "Or more.\n"
#define EXTENSION STRINGIFY_ARG(.so.3)
#define LIBRARY PREFIX "bind" DEBUG_SUFFIX EXTENSION

static const char* const libraries[] = {LIBRARY, "other" EXTENSION};

int main()
{
  const char* path = "File" MENU_SEP_SPACED "Open" MENU_SEP;
  const char* doc = "size: " SIZE_DOC;
  printf("%s " MENU_SEP " %s" DEBUG_SUFFIX " %s\n", path, QUOTED, ui::separator());
  printf("%s%s %s\n", doc, libraries[0], libraries[1]);
  return strcmp(path, "File \xe2\x96\xb8 Open\xe2\x96\xb8") == 0 && strcmp(doc, "size: Vector dimensions in [1, 32]. Or more.\n") == 0 &&
             strcmp(libraries[0], "libbind.so.3") == 0 && strcmp(QUOTED, "\"text\"") == 0
         ? 0
         : 1;
}
