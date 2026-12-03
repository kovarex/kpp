/* stb_dxt's differential harness (docs/path-to-factorio.md, "Converting the C libraries"): built once with the C
   library (stb_dxt.h's implementation as kpp-native's header_only.c compiled it, the internals the game calls under
   their own names: c-libraries\stb_dxt\implementation.c) and once converted with it, it must print the same bytes.
   The game compresses the sprites it loads into BC1, BC3, BC4 and BC5 blocks with DXTCompression, its own
   compressor: SSE where it has it, else stb_dxt's internals (stb__EvalColors, stb__MatchColorsBlock,
   stb__OptimizeColorsBlock, stb__RefineBlock and the single-color tables stb__OMatch5 and stb__OMatch6, which
   stb__InitDXT fills; stb__DitherBlock where it dithers), and stb__CompressAlphaBlock for BC4 and BC5 on every
   processor. The harness calls:
   - each internal on its own, on blocks of many kinds (noise, a constant color, one whose alpha alone varies, two
     colors, a gradient, near a constant, grays, one channel, a palette, extremes, a sprite's edge, steps, colors
     that make stb__OptimizeColorsBlock fall back to the luma weights), with endpoints and masks of each kind (from
     the block as the compressor finds them, at random, every one where that is small);
   - the library's three functions in each mode on the same kinds of blocks;
   - the game's compressor without SSE (DXTCompression's other branch, as it has it) on sprites it draws, into BC1,
     BC3, BC4 and BC5, with the borders and the padding of BitmapUtil's copyAnd4x4BlockCompressWithDuplicatedBorder.
   It prints the tables, a few results of each in full and the rest as hashes, each over a group of calls.

     stb_dxt > output.txt (harness.cmd stb_dxt builds and compares both) */
#include <stb_image/stb_dxt.h>
#include <stdio.h>
#include <string.h>

/* The internals the game's compressor calls: static in stb_dxt.h, the library's own names in its conversion
   (c-libraries\stb_dxt\source-edits.txt) and in implementation.c. */
void stb__InitDXT(void);
void stb__EvalColors(unsigned char* color, unsigned short c0, unsigned short c1);
void stb__DitherBlock(unsigned char* dest, unsigned char* block);
unsigned int stb__MatchColorsBlock(unsigned char* block, unsigned char* color, int dither);
void stb__OptimizeColorsBlock(unsigned char* block, unsigned short* pmax16, unsigned short* pmin16);
int stb__RefineBlock(unsigned char* block, unsigned short* pmax16, unsigned short* pmin16, unsigned int mask);
void stb__CompressAlphaBlock(unsigned char* dest, unsigned char* src, int stride);
extern unsigned char stb__OMatch5[256][2];
extern unsigned char stb__OMatch6[256][2];

static unsigned long long state = 0x9E3779B97F4A7C15ull;
static unsigned int nextRandom(void)
{
  state ^= state << 13;
  state ^= state >> 7;
  state ^= state << 17;
  return (unsigned int)(state >> 16);
}

/* A number from low to high, both included. */
static int between(int low, int high) { return low + (int)(nextRandom() % (unsigned int)(high - low + 1)); }

static const unsigned long long hashStart = 0xCBF29CE484222325ull;

static unsigned long long hashBytes(unsigned long long hash, const unsigned char* bytes, int count)
{
  int i;
  for (i = 0; i < count; ++i)
  {
    hash ^= bytes[i];
    hash *= 0x100000001B3ull;
  }
  return hash;
}

static unsigned long long hashWord(unsigned long long hash, unsigned int word)
{
  unsigned char bytes[4];
  bytes[0] = (unsigned char)word;
  bytes[1] = (unsigned char)(word >> 8);
  bytes[2] = (unsigned char)(word >> 16);
  bytes[3] = (unsigned char)(word >> 24);
  return hashBytes(hash, bytes, 4);
}

static void printBytes(const unsigned char* bytes, int count)
{
  int i;
  for (i = 0; i < count; ++i)
    printf("%02x", bytes[i]);
}

static unsigned char clampByte(int value) { return (unsigned char)(value < 0 ? 0 : value > 255 ? 255 : value); }

enum { KINDS = 13 };
static const char* const kindNames[KINDS] = {"noise", "constant", "alpha", "two", "gradient", "near",    "gray",
                                             "channel", "palette", "extremes", "edge", "steps", "luma axis"};

/* Colors in the plane across the gray axis through a middle color, in pairs about it, with the channels' ranges
   equal: the ranges, where stb__OptimizeColorsBlock starts its power iteration, are then the colors' covariance's
   null vector, and it falls back to the luma weights though the colors vary by up to 48 (near a constant color, the
   only other blocks that fall back, a change of a weight by one never reorders the colors). */
static void makeLumaBlock(unsigned char* block, unsigned char alpha)
{
  int offsets[16][2], order[16], middle[3], i, n = 4;
  int range = between(8, 24);
  for (i = 0; i < 3; ++i)
    middle[i] = between(range, 255 - range);
  /* the offset (a, b) is the color middle + (a + b, -a, -b): these four give each channel the range 2 * range */
  offsets[0][0] = range;
  offsets[0][1] = 0;
  offsets[1][0] = -range;
  offsets[1][1] = 0;
  offsets[2][0] = 0;
  offsets[2][1] = range;
  offsets[3][0] = 0;
  offsets[3][1] = -range;
  while (n < 16)
  {
    int a = between(-range, range);
    int b = between(-range, range);
    if (a + b < -range || a + b > range)
      continue;
    offsets[n][0] = a;
    offsets[n][1] = b;
    offsets[n + 1][0] = -a;
    offsets[n + 1][1] = -b;
    n += 2;
  }
  for (i = 0; i < 16; ++i)
    order[i] = i;
  for (i = 15; i > 0; --i)
  {
    int j = between(0, i);
    int swapped = order[i];
    order[i] = order[j];
    order[j] = swapped;
  }
  for (i = 0; i < 16; ++i)
  {
    unsigned char* pixel = block + i * 4;
    int a = offsets[order[i]][0], b = offsets[order[i]][1];
    pixel[0] = (unsigned char)(middle[0] + a + b);
    pixel[1] = (unsigned char)(middle[1] - a);
    pixel[2] = (unsigned char)(middle[2] - b);
    pixel[3] = alpha;
  }
}

/* A 4 by 4 block of RGBA pixels of a kind (kindNames). */
static void makeBlock(unsigned char* block, int kind)
{
  unsigned char first[4], second[4], palette[4][4];
  int i, c, direction, channel, split, colors;
  for (c = 0; c < 4; ++c)
    first[c] = (unsigned char)nextRandom();
  for (c = 0; c < 4; ++c)
    second[c] = (unsigned char)nextRandom();
  for (i = 0; i < 4; ++i)
    for (c = 0; c < 4; ++c)
      palette[i][c] = (unsigned char)nextRandom();
  direction = between(0, 3);
  channel = between(0, 2);
  split = between(1, 3);
  colors = between(3, 4);
  if (kind == 12)
  {
    makeLumaBlock(block, first[3]);
    return;
  }
  for (i = 0; i < 16; ++i)
  {
    unsigned char* pixel = block + i * 4;
    int x = i & 3, y = i >> 2, t = 0;
    switch (kind)
    {
    case 0:
      for (c = 0; c < 4; ++c)
        pixel[c] = (unsigned char)nextRandom();
      break;
    case 1:
      memcpy(pixel, first, 4);
      break;
    case 2:
      memcpy(pixel, first, 3);
      pixel[3] = (unsigned char)nextRandom();
      break;
    case 3:
      memcpy(pixel, (nextRandom() & 1) ? first : second, 4);
      break;
    case 4:
      t = direction == 0 ? 2 * x : direction == 1 ? 2 * y : direction == 2 ? x + y : x - y + 3;
      for (c = 0; c < 4; ++c)
        pixel[c] = (unsigned char)(first[c] + (second[c] - first[c]) * t / 6);
      break;
    case 5:
      for (c = 0; c < 4; ++c)
        pixel[c] = clampByte(first[c] + between(-2, 2));
      break;
    case 6:
      pixel[0] = (unsigned char)nextRandom();
      pixel[1] = pixel[0];
      pixel[2] = pixel[0];
      pixel[3] = first[3];
      break;
    case 7:
      memcpy(pixel, first, 4);
      pixel[channel] = (unsigned char)nextRandom();
      break;
    case 8:
      memcpy(pixel, palette[between(0, colors - 1)], 4);
      break;
    case 9:
      for (c = 0; c < 4; ++c)
        pixel[c] = (nextRandom() & 1) ? 255 : 0;
      break;
    case 10:
      /* a sprite's edge: transparent (black, or what the image had) left of the split, the sprite right of it */
      if (x < split)
      {
        if (first[3] & 1)
          memset(pixel, 0, 4);
        else
        {
          memcpy(pixel, second, 3);
          pixel[3] = 0;
        }
      }
      else
      {
        for (c = 0; c < 3; ++c)
          pixel[c] = (unsigned char)(first[c] + (second[c] - first[c]) * y / 3);
        pixel[3] = (unsigned char)(x == split ? 128 : 255);
      }
      break;
    default:
      for (c = 0; c < 4; ++c)
        pixel[c] = (unsigned char)(between(0, 3) * 85);
      break;
    }
  }
}

/* The single-color tables, before and after stb__InitDXT fills them (in implementation.c's C build, they are
   copied as it does). */
static void tables(void)
{
  int i, j;
  unsigned long long hash = hashBytes(hashStart, &stb__OMatch5[0][0], 512);
  hash = hashBytes(hash, &stb__OMatch6[0][0], 512);
  printf("tables before stb__InitDXT: hash %016llx\n", hash);
  stb__InitDXT();
  for (i = 0; i < 256; i += 16)
  {
    printf("stb__OMatch5 %3d:", i);
    for (j = 0; j < 16; ++j)
      printf(" %02x%02x", stb__OMatch5[i + j][0], stb__OMatch5[i + j][1]);
    printf("\n");
  }
  for (i = 0; i < 256; i += 16)
  {
    printf("stb__OMatch6 %3d:", i);
    for (j = 0; j < 16; ++j)
      printf(" %02x%02x", stb__OMatch6[i + j][0], stb__OMatch6[i + j][1]);
    printf("\n");
  }
  stb__InitDXT();
  hash = hashBytes(hashStart, &stb__OMatch5[0][0], 512);
  hash = hashBytes(hash, &stb__OMatch6[0][0], 512);
  printf("tables after a second stb__InitDXT: hash %016llx\n", hash);
}

/* The four colors of two endpoints (the last two lack their alpha: the bytes before the call stay). */
static void evalColors(void)
{
  static const unsigned short pairs[8][2] = {{0, 0},          {0xFFFF, 0},      {0, 0xFFFF},      {0xF800, 0x07E0},
                                             {0x001F, 0xF81F}, {0x8410, 0x8410}, {0x1234, 0xFEDC}, {0x7BEF, 0x8430}};
  unsigned char color[16];
  unsigned long long hash = hashStart;
  int c0, c1, n, side;
  for (c0 = 0; c0 < 65536; ++c0)
  {
    memset(color, 0xA5, sizeof(color));
    stb__EvalColors(color, (unsigned short)c0, (unsigned short)(c0 ^ 0xFFFF));
    hash = hashBytes(hash, color, 16);
    if ((c0 & 8191) == 8191)
    {
      printf("stb__EvalColors c0 %5d to %5d, c1 its complement: hash %016llx\n", c0 - 8191, c0, hash);
      hash = hashStart;
    }
  }
  for (side = 0; side < 2; ++side)
  {
    for (c1 = 0; c1 < 65536; ++c1)
    {
      memset(color, 0x3C, sizeof(color));
      stb__EvalColors(color, (unsigned short)(side ? 0xFFFF : 0), (unsigned short)c1);
      hash = hashBytes(hash, color, 16);
    }
    printf("stb__EvalColors c0 %04x, every c1: hash %016llx\n", side ? 0xFFFF : 0, hash);
    hash = hashStart;
  }
  for (n = 1; n <= 200000; ++n)
  {
    c0 = (int)(nextRandom() & 0xFFFF);
    c1 = (int)(nextRandom() & 0xFFFF);
    memset(color, 0xC3, sizeof(color));
    stb__EvalColors(color, (unsigned short)c0, (unsigned short)c1);
    hash = hashBytes(hash, color, 16);
    if (n % 20000 == 0)
    {
      printf("stb__EvalColors random %6d: hash %016llx\n", n, hash);
      hash = hashStart;
    }
  }
  for (n = 0; n < 8; ++n)
  {
    memset(color, 0xA5, sizeof(color));
    stb__EvalColors(color, pairs[n][0], pairs[n][1]);
    printf("stb__EvalColors %04x %04x: ", pairs[n][0], pairs[n][1]);
    printBytes(color, 16);
    printf("\n");
  }
}

/* Endpoints for a block: as the compressor finds them (0), at random (1), one color (2). */
static void endpoints(unsigned char* block, int how, unsigned short* max16, unsigned short* min16)
{
  if (how == 0)
    stb__OptimizeColorsBlock(block, max16, min16);
  else
  {
    *max16 = (unsigned short)nextRandom();
    *min16 = how == 2 ? *max16 : (unsigned short)nextRandom();
  }
}

/* Each block's indices into the four colors of its endpoints' (from it, at random, the same twice) or of any 16
   bytes, with and without dithering. */
static void matchColorsBlock(void)
{
  unsigned char block[64], color[16];
  int kind, dither, n, i;
  for (kind = 0; kind < KINDS; ++kind)
    for (dither = 0; dither < 2; ++dither)
    {
      unsigned long long hash = hashStart;
      for (n = 0; n < 4000; ++n)
      {
        unsigned short max16, min16;
        unsigned int mask;
        makeBlock(block, kind);
        if (n % 4 == 3)
          for (i = 0; i < 16; ++i)
            color[i] = (unsigned char)nextRandom();
        else
        {
          endpoints(block, n % 4, &max16, &min16);
          memset(color, 0xA5, sizeof(color));
          stb__EvalColors(color, max16, min16);
        }
        mask = stb__MatchColorsBlock(block, color, dither);
        hash = hashWord(hash, mask);
        if (n < 4)
        {
          printf("stb__MatchColorsBlock %s dither %d: block ", kindNames[kind], dither);
          printBytes(block, 64);
          printf(", colors ");
          printBytes(color, 16);
          printf(": %08x\n", mask);
        }
      }
      printf("stb__MatchColorsBlock %s dither %d: 4,000 blocks, hash %016llx\n", kindNames[kind], dither, hash);
    }
}

/* Each block's endpoints along its principal axis. */
static void optimizeColorsBlock(void)
{
  unsigned char block[64];
  int kind, n;
  for (kind = 0; kind < KINDS; ++kind)
  {
    unsigned long long hash = hashStart;
    for (n = 0; n < 4000; ++n)
    {
      unsigned short max16 = 0x5A5A, min16 = 0xA5A5;
      makeBlock(block, kind);
      stb__OptimizeColorsBlock(block, &max16, &min16);
      hash = hashWord(hash, (unsigned int)max16 << 16 | min16);
      if (n < 3)
      {
        printf("stb__OptimizeColorsBlock %s: block ", kindNames[kind]);
        printBytes(block, 64);
        printf(": %04x %04x\n", max16, min16);
      }
    }
    printf("stb__OptimizeColorsBlock %s: 4,000 blocks, hash %016llx\n", kindNames[kind], hash);
  }
}

/* A mask of the indices: of the block's matched colors (0), at random (1), one index for every pixel (2: the
   single-color match), two indices (3). */
static unsigned int maskFor(unsigned char* block, int how, unsigned short max16, unsigned short min16)
{
  unsigned char color[16];
  unsigned int mask = 0, low, high;
  int i;
  switch (how)
  {
  case 0:
    memset(color, 0xA5, sizeof(color));
    stb__EvalColors(color, max16, min16);
    return stb__MatchColorsBlock(block, color, 0);
  case 1:
    low = nextRandom();
    high = nextRandom();
    return low ^ high << 16;
  case 2:
    return 0x55555555u * (nextRandom() & 3);
  default:
    low = nextRandom() & 3;
    high = nextRandom() & 3;
    for (i = 0; i < 16; ++i)
      mask |= ((nextRandom() & 1) ? high : low) << (2 * i);
    return mask;
  }
}

/* Each block's endpoints refined by least squares from a mask and endpoints of each kind, and whether they changed. */
static void refineBlock(void)
{
  unsigned char block[64];
  int kind, n;
  for (kind = 0; kind < KINDS; ++kind)
  {
    unsigned long long hash = hashStart;
    for (n = 0; n < 4000; ++n)
    {
      unsigned short max16, min16;
      unsigned int mask;
      int changed;
      makeBlock(block, kind);
      endpoints(block, n % 3, &max16, &min16);
      mask = maskFor(block, (n / 3) % 4, max16, min16);
      changed = stb__RefineBlock(block, &max16, &min16, mask);
      hash = hashWord(hash, (unsigned int)max16 << 16 | min16);
      hash = hashWord(hash, (unsigned int)changed);
      if (n < 4)
      {
        printf("stb__RefineBlock %s: block ", kindNames[kind]);
        printBytes(block, 64);
        printf(", mask %08x: %d %04x %04x\n", mask, changed, max16, min16);
      }
    }
    printf("stb__RefineBlock %s: 4,000 blocks, hash %016llx\n", kindNames[kind], hash);
  }
}

/* Each block dithered to 565 colors (its alpha bytes stay as they were in the destination). */
static void ditherBlock(void)
{
  unsigned char block[64], dithered[64];
  int kind, n;
  for (kind = 0; kind < KINDS; ++kind)
  {
    unsigned long long hash = hashStart;
    for (n = 0; n < 2000; ++n)
    {
      makeBlock(block, kind);
      memset(dithered, 0x5A, sizeof(dithered));
      stb__DitherBlock(dithered, block);
      hash = hashBytes(hash, dithered, 64);
      if (n < 2)
      {
        printf("stb__DitherBlock %s: block ", kindNames[kind]);
        printBytes(block, 64);
        printf(": ");
        printBytes(dithered, 64);
        printf("\n");
      }
    }
    printf("stb__DitherBlock %s: 2,000 blocks, hash %016llx\n", kindNames[kind], hash);
  }
}

enum { ALPHA_KINDS = 8 };
static const char* const alphaKindNames[ALPHA_KINDS] = {"noise",  "constant", "two",     "within 7",
                                                        "within 20", "ramp",   "extremes", "near opaque"};

/* 16 values, each `stride` bytes after the one before, of a kind (alphaKindNames); the bytes between them are noise. */
static void makeAlphas(unsigned char* values, int stride, int kind)
{
  int first = between(0, 255), second = between(0, 255), low = between(0, 248), base = between(0, 235);
  int step = between(1, 17);
  int i, j;
  for (i = 0; i < 16; ++i)
  {
    unsigned char* value = values + i * stride;
    for (j = 1; j < stride; ++j)
      value[j] = (unsigned char)nextRandom();
    switch (kind)
    {
    case 0:
      value[0] = (unsigned char)nextRandom();
      break;
    case 1:
      value[0] = (unsigned char)first;
      break;
    case 2:
      value[0] = (unsigned char)((nextRandom() & 1) ? first : second);
      break;
    case 3:
      value[0] = (unsigned char)(low + between(0, 7));
      break;
    case 4:
      value[0] = (unsigned char)(base + between(0, 20));
      break;
    case 5:
      value[0] = clampByte(first + (i - 8) * step);
      break;
    case 6:
      value[0] = (nextRandom() & 1) ? 255 : 0;
      break;
    default:
      value[0] = (unsigned char)between(250, 255);
      break;
    }
  }
}

/* Each alpha block (BC4's, and BC3's alpha): its two values and 16 indices, at the strides the game uses (1 for a
   one-channel image, 2 for BC5's, 4 for RGBA's) and at 3. Four bytes after the eight it writes must stay. */
static void compressAlphaBlock(void)
{
  static const int strides[4] = {1, 2, 3, 4};
  unsigned char values[64], dest[12];
  int s, kind, n;
  for (s = 0; s < 4; ++s)
    for (kind = 0; kind < ALPHA_KINDS; ++kind)
    {
      unsigned long long hash = hashStart;
      for (n = 0; n < 3000; ++n)
      {
        makeAlphas(values, strides[s], kind);
        memset(dest, 0x5A, sizeof(dest));
        stb__CompressAlphaBlock(dest, values, strides[s]);
        hash = hashBytes(hash, dest, 12);
        if (n < 2)
        {
          printf("stb__CompressAlphaBlock stride %d %s: ", strides[s], alphaKindNames[kind]);
          printBytes(values, 16 * strides[s]);
          printf(": ");
          printBytes(dest, 12);
          printf("\n");
        }
      }
      printf("stb__CompressAlphaBlock stride %d %s: 3,000 blocks, hash %016llx\n", strides[s], alphaKindNames[kind],
             hash);
    }
}

/* The library's functions: stb_compress_dxt_block in each mode, with and without alpha (BC3 and BC1), and BC4's
   and BC5's of one and two channels. Four bytes after a block must stay, and its source too. */
static void library(void)
{
  unsigned char block[64], copy[64], dest[20], red[16], green[16];
  int kind, alpha, mode, n, i, bytes;
  for (kind = 0; kind < KINDS; ++kind)
    for (alpha = 0; alpha < 2; ++alpha)
      for (mode = 0; mode < 4; ++mode)
      {
        unsigned long long hash = hashStart;
        bytes = alpha ? 16 : 8;
        for (n = 0; n < 1000; ++n)
        {
          makeBlock(block, kind);
          memcpy(copy, block, 64);
          memset(dest, 0x5A, sizeof(dest));
          stb_compress_dxt_block(dest, block, alpha, mode);
          hash = hashBytes(hash, dest, bytes + 4);
          if (memcmp(copy, block, 64) != 0)
            printf("stb_compress_dxt_block %s alpha %d mode %d: the source changed\n", kindNames[kind], alpha, mode);
          if (n < 1)
          {
            printf("stb_compress_dxt_block %s alpha %d mode %d: ", kindNames[kind], alpha, mode);
            printBytes(block, 64);
            printf(": ");
            printBytes(dest, bytes + 4);
            printf("\n");
          }
        }
        printf("stb_compress_dxt_block %s alpha %d mode %d: 1,000 blocks, hash %016llx\n", kindNames[kind], alpha, mode,
               hash);
      }
  for (kind = 0; kind < ALPHA_KINDS; ++kind)
  {
    unsigned long long bc4 = hashStart, bc5 = hashStart;
    for (n = 0; n < 2000; ++n)
    {
      makeAlphas(block, 1, kind);
      memset(dest, 0x5A, sizeof(dest));
      stb_compress_bc4_block(dest, block);
      bc4 = hashBytes(bc4, dest, 12);
      makeAlphas(red, 1, kind);
      makeAlphas(green, 1, (kind + n) % ALPHA_KINDS);
      for (i = 0; i < 16; ++i)
      {
        block[i * 2] = red[i];
        block[i * 2 + 1] = green[i];
      }
      memset(dest, 0x5A, sizeof(dest));
      stb_compress_bc5_block(dest, block);
      bc5 = hashBytes(bc5, dest, 20);
      if (n < 1)
      {
        printf("stb_compress_bc5_block %s: ", alphaKindNames[kind]);
        printBytes(block, 32);
        printf(": ");
        printBytes(dest, 20);
        printf("\n");
      }
    }
    printf("stb_compress_bc4_block %s: 2,000 blocks, hash %016llx\n", alphaKindNames[kind], bc4);
    printf("stb_compress_bc5_block %s: 2,000 blocks, hash %016llx\n", alphaKindNames[kind], bc5);
  }
}

/* The game's compressor where it has no SSE (DXTCompression's fastCompressColorBlock, fastOptimizeColorsBlock,
   fastEvalColors, fastMatchColorsBlock, fastRefineBlock and fastCompressAlphaBlockStride4 on arm64): stb_dxt's
   steps, through its internals and its tables, as the game has them. */
static void gameInit(void)
{
  static int init = 1;
  if (init)
  {
    stb__InitDXT();
    init = 0;
  }
}

static void gameColorBlock(unsigned char* dest, unsigned char* block, int mode)
{
  unsigned int mask;
  int i, dither, refineCount;
  unsigned short max16, min16;
  unsigned char dithered[16 * 4], color[4 * 4];
  dither = mode & STB_DXT_DITHER;
  refineCount = (mode & STB_DXT_HIGHQUAL) ? 2 : 1;
  for (i = 1; i < 16; i++)
    if (memcmp(block + i * 4, block, 4) != 0)
      break;
  gameInit();
  if (i == 16)
  {
    int r = block[0], g = block[1], b = block[2];
    mask = 0xaaaaaaaa;
    max16 = (unsigned short)((stb__OMatch5[r][0] << 11) | (stb__OMatch6[g][0] << 5) | stb__OMatch5[b][0]);
    min16 = (unsigned short)((stb__OMatch5[r][1] << 11) | (stb__OMatch6[g][1] << 5) | stb__OMatch5[b][1]);
  }
  else
  {
    if (dither)
      stb__DitherBlock(dithered, block);
    gameInit();
    stb__OptimizeColorsBlock(dither ? dithered : block, &max16, &min16);
    if (max16 != min16)
    {
      gameInit();
      stb__EvalColors(color, max16, min16);
      gameInit();
      mask = stb__MatchColorsBlock(block, color, dither);
    }
    else
      mask = 0;
    for (i = 0; i < refineCount; i++)
    {
      unsigned int lastMask = mask;
      if (stb__RefineBlock(dither ? dithered : block, &max16, &min16, mask))
      {
        if (max16 != min16)
        {
          gameInit();
          stb__EvalColors(color, max16, min16);
          gameInit();
          mask = stb__MatchColorsBlock(block, color, dither);
        }
        else
        {
          mask = 0;
          break;
        }
      }
      if (mask == lastMask)
        break;
    }
  }
  if (max16 < min16)
  {
    unsigned short t = min16;
    min16 = max16;
    max16 = t;
    mask ^= 0x55555555;
  }
  dest[0] = (unsigned char)max16;
  dest[1] = (unsigned char)(max16 >> 8);
  dest[2] = (unsigned char)min16;
  dest[3] = (unsigned char)(min16 >> 8);
  dest[4] = (unsigned char)mask;
  dest[5] = (unsigned char)(mask >> 8);
  dest[6] = (unsigned char)(mask >> 16);
  dest[7] = (unsigned char)(mask >> 24);
}

static void gameAlphaBlock(unsigned char* dest, unsigned char* block, int channel)
{
  gameInit();
  stb__CompressAlphaBlock(dest, block + channel, 4);
}

/* DXTCompression's compress_dxt_block: BC3's alpha, then the colors with alpha opaque, or BC1's colors alone. */
static void gameDxtBlock(unsigned char* dest, const unsigned char* source, int alpha, int mode)
{
  unsigned char data[16][4];
  gameInit();
  if (alpha)
  {
    int i;
    gameAlphaBlock(dest, (unsigned char*)source, 3);
    dest += 8;
    memcpy(data, source, 4 * 16);
    for (i = 0; i < 16; ++i)
      data[i][3] = 255;
    source = &data[0][0];
  }
  gameColorBlock(dest, (unsigned char*)source, mode);
}

enum { SPRITES = 5 };
static const char* const spriteNames[SPRITES] = {"disc", "noise", "gradient", "icon", "checker"};

/* An RGBA sprite drawn with integers alone: a disc whose edge's coverage is counted on 4 by 4 subsamples, shaded,
   on transparent black; noise; a gradient; an icon (an outlined rounded square of two tones); a checker of
   transparent and opaque cells. */
static void drawSprite(unsigned char* image, int width, int height, int sprite)
{
  int x, y, sx, sy;
  int radius = (width < height ? width : height) * 3 / 8 + 1;
  for (y = 0; y < height; ++y)
    for (x = 0; x < width; ++x)
    {
      unsigned char* pixel = image + (y * width + x) * 4;
      int covered = 0, dx, dy, inside, edge;
      switch (sprite)
      {
      case 0:
        for (sy = 0; sy < 4; ++sy)
          for (sx = 0; sx < 4; ++sx)
          {
            dx = (x * 4 + sx) * 2 + 1 - width * 4;
            dy = (y * 4 + sy) * 2 + 1 - height * 4;
            covered += dx * dx + dy * dy <= radius * radius * 64;
          }
        if (covered == 0)
          memset(pixel, 0, 4);
        else
        {
          pixel[0] = (unsigned char)(230 - x * 120 / width);
          pixel[1] = (unsigned char)(200 - y * 150 / height);
          pixel[2] = (unsigned char)(60 + (x + y) * 60 / (width + height));
          pixel[3] = (unsigned char)(covered * 255 / 16);
        }
        break;
      case 1:
        pixel[0] = (unsigned char)nextRandom();
        pixel[1] = (unsigned char)nextRandom();
        pixel[2] = (unsigned char)nextRandom();
        pixel[3] = (unsigned char)nextRandom();
        break;
      case 2:
        pixel[0] = (unsigned char)(width > 1 ? x * 255 / (width - 1) : 128);
        pixel[1] = (unsigned char)(height > 1 ? y * 255 / (height - 1) : 128);
        pixel[2] = (unsigned char)((x + y) * 255 / (width + height));
        pixel[3] = (unsigned char)(255 - (x * 7 + y * 3) % 64);
        break;
      case 3:
        dx = x * 2 + 1 - width;
        dy = y * 2 + 1 - height;
        dx = dx < 0 ? -dx : dx;
        dy = dy < 0 ? -dy : dy;
        inside = dx < width - 2 && dy < height - 2 && dx + dy < width + height - 6;
        edge = inside && (dx >= width - 5 || dy >= height - 5);
        pixel[0] = (unsigned char)(edge ? 20 : inside ? (y < height / 2 ? 240 : 180) : 0);
        pixel[1] = (unsigned char)(edge ? 20 : inside ? (y < height / 2 ? 190 : 120) : 0);
        pixel[2] = (unsigned char)(edge ? 30 : inside ? 40 : 0);
        pixel[3] = (unsigned char)(inside ? 255 : 0);
        break;
      default:
        inside = ((x / 3) + (y / 3)) % 2;
        pixel[0] = (unsigned char)(inside ? 250 : 30 + x);
        pixel[1] = (unsigned char)(inside ? 40 : 30 + y);
        pixel[2] = (unsigned char)(inside ? 90 : 200);
        pixel[3] = (unsigned char)(inside ? 255 : 0);
        break;
      }
    }
}

enum { FORMATS = 7 };
static const char* const formatNames[FORMATS] = {"BC1", "BC3", "BC3 dithered high quality", "BC4 red", "BC4 alpha",
                                                 "BC5", "BC4 of one channel"};

/* A sprite compressed as BitmapUtil's copyAnd4x4BlockCompressWithDuplicatedBorder does: `border` pixels of its edge
   around it, its blocks 4 by 4, the last ones padded with its last column and row. */
static void compressSprite(const unsigned char* image, int width, int height, int sprite, int border, int format)
{
  unsigned char block[64], single[16], dest[20], middle[20];
  int outWidth = width + 2 * border, outHeight = height + 2 * border;
  int blocksX = (outWidth + 3) / 4, blocksY = (outHeight + 3) / 4;
  int bx, by, x, y, bytes = format == 1 || format == 2 || format == 5 ? 16 : 8;
  unsigned long long hash = hashStart;
  for (by = 0; by < blocksY; ++by)
    for (bx = 0; bx < blocksX; ++bx)
    {
      for (y = 0; y < 4; ++y)
        for (x = 0; x < 4; ++x)
        {
          int sx = bx * 4 + x - border, sy = by * 4 + y - border;
          sx = sx < 0 ? 0 : sx >= width ? width - 1 : sx;
          sy = sy < 0 ? 0 : sy >= height ? height - 1 : sy;
          memcpy(block + (y * 4 + x) * 4, image + (sy * width + sx) * 4, 4);
          single[y * 4 + x] = image[(sy * width + sx) * 4 + 1];
        }
      memset(dest, 0x5A, sizeof(dest));
      switch (format)
      {
      case 0:
        gameDxtBlock(dest, block, 0, STB_DXT_NORMAL);
        break;
      case 1:
        gameDxtBlock(dest, block, 1, STB_DXT_NORMAL);
        break;
      case 2:
        gameDxtBlock(dest, block, 1, STB_DXT_DITHER | STB_DXT_HIGHQUAL);
        break;
      case 3:
        gameAlphaBlock(dest, block, 0);
        break;
      case 4:
        gameAlphaBlock(dest, block, 3);
        break;
      case 5:
        gameAlphaBlock(dest, block, 0);
        gameAlphaBlock(dest + 8, block, 1);
        break;
      default:
        gameInit();
        stb__CompressAlphaBlock(dest, single, 1);
        break;
      }
      hash = hashBytes(hash, dest, bytes + 4);
      if (bx == blocksX / 2 && by == blocksY / 2)
        memcpy(middle, dest, sizeof(middle));
    }
  printf("the game's %s of the %s sprite %dx%d, border %d: middle block ", formatNames[format], spriteNames[sprite],
         width, height, border);
  printBytes(middle, bytes + 4);
  printf(", %d blocks, hash %016llx\n", blocksX * blocksY, hash);
}

static void gameSprites(void)
{
  static const int sizes[7][2] = {{1, 1}, {3, 5}, {4, 4}, {13, 7}, {32, 32}, {64, 48}, {150, 98}};
  static unsigned char image[150 * 98 * 4];
  int size, sprite, border, format;
  for (sprite = 0; sprite < SPRITES; ++sprite)
    for (size = 0; size < 7; ++size)
    {
      drawSprite(image, sizes[size][0], sizes[size][1], sprite);
      printf("the %s sprite %dx%d: hash %016llx\n", spriteNames[sprite], sizes[size][0], sizes[size][1],
             hashBytes(hashStart, image, sizes[size][0] * sizes[size][1] * 4));
      for (border = 0; border < 3; ++border)
        for (format = 0; format < FORMATS; ++format)
          compressSprite(image, sizes[size][0], sizes[size][1], sprite, border, format);
    }
}

int main(void)
{
  tables();
  evalColors();
  matchColorsBlock();
  optimizeColorsBlock();
  refineBlock();
  ditherBlock();
  compressAlphaBlock();
  library();
  gameSprites();
  return 0;
}
