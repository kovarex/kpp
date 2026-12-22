#pragma once
#include "symbols.h"
#define PREFIX "lib"
namespace ui {
/** The separator of menus' texts. */
#define MENU_SEP STR_TRIANGLE
#define MENU_SEP_SPACED " " MENU_SEP " "
#define QUOTED STR_QUOTE "text" STR_QUOTE
#define NAMED_ARRAY STACK_ARRAY
inline const char* separator() { return MENU_SEP; }
}
