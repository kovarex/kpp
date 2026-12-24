// cppinput: a number the build defines (a -D flag, OpenImageIO's `-DOIIO_OPENEXR_CORE_DEFAULT=1`, which reaches the
// converter in --convert-predefines' file: a_number_the_build_defines_is_its_value.predefines here) is that number at its
// uses: the source defines it only where the build does not, so no converted file declares it. The language's
// `__cplusplus` is the number that the file's #if lines were read with. (Until 2026-12-22 the uses stayed names, "not
// declared": OpenImageIO's one and __cplusplus in Eigen, abseil, oneTBB, json, toml11 and ufbx.)
#include <cstdio>

#ifndef TOOL_CORE_DEFAULT
#define TOOL_CORE_DEFAULT 0
#endif
#ifndef TOOL_SCALE
#define TOOL_SCALE 1.0
#endif

static int tool_core(TOOL_CORE_DEFAULT);
#define TOOL_LANGUAGE __cplusplus
const auto kLanguage = TOOL_LANGUAGE;

static bool newer()
{
#if __cplusplus >= 202002L
  return __cplusplus >= 202002L;
#else
  return false;
#endif
}

int main()
{
  double scaled = 3 * TOOL_SCALE;
  printf("%d %.1f %d\n", tool_core, scaled, TOOL_CORE_DEFAULT + 1);
  // (a string's text and a longer name stay)
  const char* text = "TOOL_CORE_DEFAULT";
  int TOOL_CORE_DEFAULT_COUNT = TOOL_CORE_DEFAULT * 2;
  return tool_core == 7 && scaled == 1.5 && TOOL_CORE_DEFAULT_COUNT == 14 && text[0] == 'T' && kLanguage == 202002L && newer() ? 0 : 1;
}
