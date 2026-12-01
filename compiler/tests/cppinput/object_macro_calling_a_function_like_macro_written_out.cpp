// An object-like macro whose text calls a function-like macro, written out at its uses: the call in its text is
// expanded there, as the preprocessor rescans it. OpenTTD's smallmap_gui.cpp: `#define MKCOLOUR_0000
// MKCOLOUR_XXXX(PixelColour{0x00})`, MKCOLOUR_XXXX a function-like macro of the file, which the text written at each
// use kept as a call (23 errors "'MKCOLOUR_XXXX' is not declared").
#include <cstdint>

struct PixelColour
{
  uint8_t p;
};

#define MKCOLOUR(x) (x)
#define MKCOLOUR_XXXX(x) (MKCOLOUR(0x01010101) * (uint32_t)(x.p))
#define MKCOLOUR_X00X(x) (MKCOLOUR(0x01000001) * (uint32_t)(x.p))
#define MKCOLOUR_0000 MKCOLOUR_XXXX(PixelColour{0x00})
#define MKCOLOUR_F00F MKCOLOUR_X00X(PixelColour{0xFF})

struct AndOr
{
  uint32_t mor;
  uint32_t mand;
};

static const AndOr _andor[] = {
  {MKCOLOUR_0000, MKCOLOUR_F00F},
  {MKCOLOUR_XXXX(PixelColour{0x02}), MKCOLOUR_0000},
};

int main()
{
  return _andor[0].mor == 0 && _andor[0].mand == 0xFF0000FF && _andor[1].mor == 0x02020202 && _andor[1].mand == 0 ? 0 : 1;
}
