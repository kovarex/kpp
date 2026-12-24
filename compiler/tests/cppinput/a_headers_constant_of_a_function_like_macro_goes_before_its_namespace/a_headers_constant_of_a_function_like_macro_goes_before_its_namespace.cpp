// A header's macro constant in a namespace, whose value is literals once its function-like macros are expanded, goes
// before the namespace, as one written with literals does: its includers' code in other namespaces names it. OpenImageIO's
// dds_pvt.h has `#define DDS_4CC_DXT1 DDS_MAKE4CC('D', 'X', 'T', '1')` in namespace DDS_pvt: until 2026-12-22 the constant
// was DDS_pvt's, "'DDS_4CC_DXT1' is not declared" in ddsinput.cpp's namespace, 18 errors of kpp's check. One whose value
// names what the namespace declares (FOURCC_VERSION) stays in it.
#include "format.h"

namespace app {
int kind(int code)
{
  switch (code) {
    case FOURCC_DXT1: return 1;
    case FOURCC_QUOTES: return 2;
    case FOURCC_SIZE8: return 3;
    default: return 0;
  }
}
}

namespace pack {
int version_of(const Header& h) { return h.kind == FOURCC_VERSION ? FOURCC_VERSION : 0; }
}

int main()
{
  return app::kind(pack::Header().code) == 1 && FOURCC_DXT1 == 0x31545844 && app::kind(FOURCC_QUOTES) == 2 &&
             app::kind('S' | 'Z' << 8 | '0' << 16 | '8' << 24) == 3 && pack::version_of(pack::Header()) == 301
         ? 0
         : 1;
}
