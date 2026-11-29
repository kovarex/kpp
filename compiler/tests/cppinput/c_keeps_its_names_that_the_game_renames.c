/* A C library's names that the converter writes otherwise in the game's C++: stb_dxt's internals, static in
   stb_dxt.h, which the game's DXTCompression calls through C names kpp-native's header_only.c gives them
   (kpp_stb__EvalColors, the tables through pointers). A C file keeps its own names: in stb_dxt's conversion they
   are the library's (c-libraries\stb_dxt), where the renamed ones would be no function of it. */
static unsigned char stb__OMatch5[256][2];
unsigned char stb__OMatch6[256][2];

static void stb__InitDXT(void)
{
  stb__OMatch5[255][0] = 31;
  stb__OMatch6[128][1] = 32;
}

void stb__EvalColors(unsigned char *color, unsigned short c0, unsigned short c1)
{
  color[0] = (unsigned char)(c0 >> 11);
  color[1] = (unsigned char)(c1 & 63);
}

int main(void)
{
  unsigned char color[2];
  stb__InitDXT();
  stb__EvalColors(color, 0xf800, 0x07e5);
  if (stb__OMatch5[255][0] != 31 || stb__OMatch6[128][1] != 32)
    return 1;
  return color[0] == 31 && color[1] == 37 ? 0 : 2;
}
