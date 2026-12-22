#pragma once
// (OpenImageIO's dds_pvt.h: codes of four characters, made by a function-like macro)
namespace pack {
#define MAKE4CC(a, b, c, d) (a | b << 8 | c << 16 | d << 24)
#define FOURCC_DXT1 MAKE4CC('D', 'X', 'T', '1')
#define FOURCC_QUOTES MAKE4CC('\'', '"', '\\', '1')
#define FOURCC_OF_SIZE(n) MAKE4CC('S', 'Z', '0', n)
#define FOURCC_SIZE8 FOURCC_OF_SIZE('8')
constexpr int version = 3;
#define VERSIONED(n) (100 * version + n)
#define FOURCC_VERSION VERSIONED(1)

struct Header
{
  int code = FOURCC_DXT1;
  int kind = FOURCC_VERSION;
};
}
