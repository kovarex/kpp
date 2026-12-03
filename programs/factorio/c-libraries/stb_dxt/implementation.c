/* stb_dxt's implementation as the game compiled it before its conversion, in kpp-native's header_only.c (in
   Factorio's C++, DXTCompression.hpp): harness.cmd's C build compiles it beside the driver, with the flags of
   clib.txt's library. Its functions are extern here, as the conversion's are (header_only.c's STB_DXT_STATIC made
   them its own), and the internals the game's compressor calls, static in stb_dxt.h, have their names here as in
   the conversion (source-edits.txt): each is renamed while the header is read, and a function of its name calls it
   (header_only.c's were kpp_stb__*). The tables are the library's after stb__InitDXT, which copies them. */
#include <string.h>

#define stb__InitDXT stb__InitDXT_static
#define stb__EvalColors stb__EvalColors_static
#define stb__DitherBlock stb__DitherBlock_static
#define stb__MatchColorsBlock stb__MatchColorsBlock_static
#define stb__OptimizeColorsBlock stb__OptimizeColorsBlock_static
#define stb__RefineBlock stb__RefineBlock_static
#define stb__CompressAlphaBlock stb__CompressAlphaBlock_static
#define stb__OMatch5 stb__OMatch5_static
#define stb__OMatch6 stb__OMatch6_static
#define STB_DXT_IMPLEMENTATION
#include <stb_image/stb_dxt.h>
#undef stb__InitDXT
#undef stb__EvalColors
#undef stb__DitherBlock
#undef stb__MatchColorsBlock
#undef stb__OptimizeColorsBlock
#undef stb__RefineBlock
#undef stb__CompressAlphaBlock
#undef stb__OMatch5
#undef stb__OMatch6

unsigned char stb__OMatch5[256][2];
unsigned char stb__OMatch6[256][2];

void stb__InitDXT(void)
{
  stb__InitDXT_static();
  memcpy(stb__OMatch5, stb__OMatch5_static, sizeof(stb__OMatch5));
  memcpy(stb__OMatch6, stb__OMatch6_static, sizeof(stb__OMatch6));
}

void stb__EvalColors(unsigned char* color, unsigned short c0, unsigned short c1)
{
  stb__EvalColors_static(color, c0, c1);
}
void stb__DitherBlock(unsigned char* dest, unsigned char* block) { stb__DitherBlock_static(dest, block); }
unsigned int stb__MatchColorsBlock(unsigned char* block, unsigned char* color, int dither)
{
  return stb__MatchColorsBlock_static(block, color, dither);
}
void stb__OptimizeColorsBlock(unsigned char* block, unsigned short* pmax16, unsigned short* pmin16)
{
  stb__OptimizeColorsBlock_static(block, pmax16, pmin16);
}
int stb__RefineBlock(unsigned char* block, unsigned short* pmax16, unsigned short* pmin16, unsigned int mask)
{
  return stb__RefineBlock_static(block, pmax16, pmin16, mask);
}
void stb__CompressAlphaBlock(unsigned char* dest, unsigned char* src, int stride)
{
  stb__CompressAlphaBlock_static(dest, src, stride);
}
