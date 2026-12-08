// cppinput: a C++ conversion with its system headers (system-macros-PLATFORM.txt) writes their string macros at its
// uses, as a C library's conversion does: one in a format (inttypes.h's PRId64: Blender's `"%" PRId64`, gflags' `"%"
// PRId32`), one in a macro of its own, and one in a printf call, whose format the rewrite into pieces then reads. Their
// names stayed, and `"%" PRId64` is no kpp: an error of kpp's check at each. A header that includes a system header
// only where its includer asks for it (loader.h, as Blender's volk.h includes vulkan_xlib.h) is no difference for the
// string macros of that system header: each use is their one text (Vulkan's VK_KHR_XLIB_SURFACE_EXTENSION_NAME in
// GHOST_ContextVK.cc was an error of the conversion: "which C++ has `"VK_KHR_xlib_surface"` here ..., and the converter
// undefined").
#include <cstdio>
#include <fakelib/fakeint.h>
#define FAKE_USE_PLATFORM_SURFACE
#include "loader.h"

#define COUNT_FORMAT "count %" FAKE_PRId64

static bool same(const char *a, const char *b)
{
  while (*a && *a == *b)
  {
    ++a;
    ++b;
  }
  return *a == *b;
}

int main()
{
  const char *format = "%" FAKE_PRId64 " and %" FAKE_PRIx32;
  const char *extension = FAKE_SURFACE_EXTENSION_NAME;
  char text[32];
  snprintf(text, sizeof(text), COUNT_FORMAT, (long long)5);
  printf("%" FAKE_PRId64 "\n", (long long)7);
  return loader_ready() == 1 && same(format, "%lld and %x") && same(extension, "fake_surface") && same(text, "count 5") ? 0 : 1;
}
