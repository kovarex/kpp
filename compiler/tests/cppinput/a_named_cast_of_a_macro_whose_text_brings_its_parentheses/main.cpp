// cppinput: a named cast of an object-like macro whose text brings the parentheses that C++'s grammar asks for there
// casts the whole text, as C++ does: Blender's bpy_app.cc `reinterpret_cast<void *> G_FLAG_INTERNET_OVERRIDE_PREF_ANY`,
// BKE_global.hh's `#define G_FLAG_INTERNET_OVERRIDE_PREF_ANY (G_FLAG_INTERNET_OVERRIDE_PREF_ONLINE |
// G_FLAG_INTERNET_OVERRIDE_PREF_OFFLINE)`. Until 2026-12-14 the conversion's parse, which reads the macro's name, lost
// at it, "expected '(' in cast", and wrote the rest of the file as C++ wrote it; the name is written in parentheses, a
// header's macro and the file's own, before an operator too.
#include <cstdint>
#include <cstdio>

#include "flags.h"

#define HALF_LIMIT (100 / 2)

struct Entry
{
  const char *name;
  void *closure;
};

static Entry entries[] = {
    {"render", reinterpret_cast<void *>(FLAG_RENDER)},
    {"any", reinterpret_cast<void *> FLAG_ANY},
};

int main()
{
  int any = int(reinterpret_cast<intptr_t>(entries[1].closure));
  long half = static_cast<long> HALF_LIMIT;
  unsigned more = static_cast<unsigned> FLAG_ANY + 1;
  printf("%d %ld %u %s\n", any, half, more, entries[0].name);
  return any == 24 && half == 50 && more == 25 ? 0 : 1;
}
