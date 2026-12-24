// cppinput: an object-like macro whose text is a name and that a text names after `::` (Blender's eevee_defines.hh
// `#define RAYTRACE_RADIANCE_FORMAT UFLOAT_11_11_10`, named `gpu::TextureFormat::RAYTRACE_RADIANCE_FORMAT`) is written
// out at those uses as the definition the text reads there gives it, its own or that of a header it includes
// (pipeline.h's), in the code and in other macros' bodies (DEFAULT_FORMAT), and at its other uses (main's bits, which
// names this file's SFLOAT_16). A text that does not read a definition keeps the name (other.cpp's namespace constant).
// Until 2026-12-14 such a macro was a constant, `const auto RADIANCE_FORMAT = UFLOAT_11_11_10;`, of a name not declared
// where it stands, and its uses after `::` names that the enumeration does not declare.
#include "formats.h"
#include "defines.h"
#include "pipeline.h"

const int SFLOAT_16 = 16;

#define DEFAULT_FORMAT gpu::TextureFormat::VARIANCE_FORMAT

namespace shading
{
int radiance();
}

int radiance_before()
{
  return int(::gpu::TextureFormat::RADIANCE_FORMAT);
}

#undef RADIANCE_FORMAT
#define RADIANCE_FORMAT UINT_8

int radiance_after()
{
  return int(gpu::TextureFormat::RADIANCE_FORMAT);
}

int main()
{
  int bits = VARIANCE_FORMAT;
  if (radiance_before() != 2 || radiance_after() != 0 || radiance_format() != gpu::TextureFormat::UFLOAT_11_11_10)
    return 1;
  if (int(DEFAULT_FORMAT) != 1 || bits != 16 || shading::radiance() != 5)
    return 2;
  return 0;
}
