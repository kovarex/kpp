// A macro made of string macros, of ones that are nothing and of what a function-like macro makes strings of its
// arguments is the literals it stands for: a constant, whose uses beside another literal are those literals.
// (OpenImageIO's `#define OIIO_INTRO_STRING "OpenImageIO " OIIO_VERSION_STRING " http://..."`, oneTBB's
// `#define RML_SERVER_NAME "libirml" DEBUG_SUFFIX ".so.1"` and its version's strings, which its
// `"\0" TBB_VERSION_STRINGS` puts beside another: until 2026-12-22 a todo, and the uses named nothing declared.)
#include <cstdio>
#include <cstring>

#include "version.h"

static const char kVersions[] = "v" TOOL_VERSION_STRING;

static bool same(const char* a, const char* b)
{
  printf("%s\n", a);
  return strcmp(a, b) == 0;
}

int main()
{
  bool intro = same(TOOL_INTRO, "Tool 3.1 (example)");
  bool version = same(TOOL_VERSION_STRING, "3.1");
  bool beside = same(kVersions, "v3.1") && same("<" TOOL_INTRO ">", "<Tool 3.1 (example)>");
  bool named = same(TOOL_NAMED, "TOOL_MAJOR: 3.1");
  bool library = same(LIBRARY_NAME, "libtool.so.2.0b");
  return intro && version && beside && named && library ? 0 : 1;
}
