// cppinput: a header the file includes as its own code, written in place of its include (overrides'
// in-place-includes.txt): imgui's stb_textedit.h, which imgui.cpp includes in its namespace ImGuiStb with its
// implementation, after the macros and the functions that implementation calls. The header's text is this file's
// code there, made with this file's macros, and on its own it is converted not at all, as no file includes it.
namespace Keys
{
#define KEY_TYPE int
#define KEY_SCALE 3
static KEY_TYPE KEY_BASE(KEY_TYPE k) { return k + 1; }
#define KEYS_IMPLEMENTATION
#include "keys.h"
}

int main()
{
  return Keys::scaled(2) == 9 && Keys::keyCount() == 2 ? 0 : 1;
}
