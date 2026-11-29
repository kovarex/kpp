/* stb_image_resize's differential harness (docs/path-to-factorio.md, "Converting the C libraries"): built once with
   the C library (stb_image_resize.h's implementation as kpp-native's header_only.c compiled it, allocating through
   kppStbirMalloc and kppStbirFree: c-libraries\stb_image_resize\implementation.c) and once converted with it, it
   must print the same bytes. The game resizes through BitmapUtil::imageResize (stbir_resize_uint8_generic: linear,
   no alpha channel, clamped edges, the default filters) a sprite's alpha before its signed distance field
   (AtlasBuilder: one channel, scaled by the sprite's pre-scale into an image with a margin of 8, its scratch memory
   the allocator's context) and the company logo of the loading screen (four channels, no context: malloc). The
   harness defines kppStbirMalloc and kppStbirFree as the game does (from the context's buffer, or malloc), and
   resizes:
   - the game's two ways, at the sizes and scales they take;
   - every data type (8, 16 and 32 bits and float) in both color spaces, with 1 to 5, 8 and 64 channels, without
     an alpha channel and with one, first or last, and each of its flags;
   - with each filter and each edge mode on each axis, upsampling, downsampling, keeping the size and mixing them;
   - at subpixel scales and offsets and from regions of the input, with rows longer than the image in the input
     and the output, through the easy and the medium APIs;
   - with a context too small (the allocation fails) and an alpha channel past the channels (refused);
   - in 1,500 random small configurations.
   The calls keep to what the library's own checks of its coefficients pass (asserts, which kpp's debug build keeps,
   and the game's C build compiled out with NDEBUG): the box filter at a whole ratio of the sizes, the triangle
   upsampling or at a whole ratio, Catmull-Rom upsampling or downsampling by less than 6, and at a subpixel scale or
   offset or from a region B-spline and Mitchell alone (elsewhere a coefficient's sum or a zero inside the filter's
   range fails them; from 1 to 48 pixels each way, the default filters, B-spline and Mitchell never did). A
   reflected edge is used only where the image is larger than the filter's margin: below that the library reads
   past the image (its edge reflects -n, which may be past the other end). For each call it prints the result, the
   memory asked for (of a context, how much was used), and a hash of the output with the bytes around it and in its
   rows' padding (with a count of those that changed, if any did); a small output also in full.

     stb_image_resize > output.txt (harness.cmd stb_image_resize builds and compares both) */
#include <stb_image/stb_image_resize.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned long long state = 0x9E3779B97F4A7C15ull;
static unsigned int nextRandom(void)
{
  state ^= state << 13;
  state ^= state >> 7;
  state ^= state << 17;
  return (unsigned int)(state >> 16);
}

/* A number from low to high, both included. */
static int between(int low, int high)
{
  return low + (int)(nextRandom() % (unsigned int)(high - low + 1));
}

#define FNV_START 0xCBF29CE484222325ull

/* FNV-1a over bytes, continued from hash. */
static unsigned long long hashBytes(unsigned long long hash, const unsigned char* bytes, size_t length)
{
  size_t i;
  for (i = 0; i < length; ++i)
  {
    hash ^= bytes[i];
    hash *= 0x100000001B3ull;
  }
  return hash;
}

/* ---- The allocator: the game's (BitmapUtil's stbirCustomMalloc and stbirCustomFree) ---- */

typedef struct
{
  unsigned char* memory;
  size_t size;
  size_t usedSize;
} AllocContext;

/* What the last call asked for, how many allocations there were, how many were given memory, and how many
   frees. */
static size_t requested;
static int allocations;
static int granted;
static int frees;

/* From the context's buffer when there is one (the game logs an error and aborts when it runs out; here the
   allocation fails, which the library returns 0 for), else malloc. */
void* kppStbirMalloc(size_t size, void* context)
{
  requested = size;
  ++allocations;
  if (context)
  {
    AllocContext* allocContext = (AllocContext*)context;
    unsigned char* memory;
    if (size + allocContext->usedSize > allocContext->size)
      return NULL;
    memory = allocContext->memory + allocContext->usedSize;
    allocContext->usedSize += size;
    ++granted;
    return memory;
  }
  ++granted;
  return malloc(size);
}

void kppStbirFree(void* pointer, void* context)
{
  ++frees;
  if (!context)
    free(pointer);
}

/* The arena a context gives out: filled with a pattern, which each call's memory is checked against after it. */
#define ARENA_SIZE (8 * 1024 * 1024)
#define ARENA_CHECK 256
static unsigned char* arena;

/* ---- Images ---- */

static const int typeSizes[] = {1, 2, 4, 4};
static const char* const typeNames[] = {"u8", "u16", "u32", "float"};
static const char* const filterNames[] = {"default", "box", "triangle", "bspline", "catmullrom", "mitchell"};
static const char* const edgeNames[] = {"", "clamp", "reflect", "wrap", "zero"};
static const char* const apiNames[] = {"resize", "subpixel", "region", "uint8", "float", "uint8_srgb",
                                       "uint8_srgb_edgemode", "uint8_generic", "uint16_generic", "float_generic"};

/* Patterns: 0 noise, 1 ramps (one per channel), 2 a checkerboard, 3 a sprite (a disc of alpha, noise under it and
   none outside), 4 solid (full, the first channel empty), 5 a dot (one full pixel), 6 stripes, 7 noise beyond the
   unit interval (floats: -0.5 to 1.5), 8 transparent (alpha 0, noise under it). */
#define PATTERNS 9

/* A pixel's channel, 0 to 65535 (for pattern 7, its float is scaled to -0.5 to 1.5). */
static unsigned int value16(int pattern, int x, int y, int c, int width, int height, int alphaChannel)
{
  switch (pattern)
  {
  case 0:
  case 7:
    return nextRandom() & 0xFFFF;
  case 1:
    switch (c % 4)
    {
    case 0:
      return width > 1 ? (unsigned int)(x * 65535 / (width - 1)) : 32768;
    case 1:
      return height > 1 ? (unsigned int)(y * 65535 / (height - 1)) : 16384;
    case 2:
      return (unsigned int)((x + y) * 65535 / (width + height));
    default:
      return 40000;
    }
  case 2:
    return ((x + y + c) & 1) ? 65535 : 0;
  case 3:
  {
    /* (the disc's coverage of the pixel, counted on 4 by 4 subsamples) */
    long long dx, dy, radius = (long long)(width < height ? width : height) * 8 * 3 / 8;
    int sx, sy, inside = 0;
    for (sy = 0; sy < 4; ++sy)
      for (sx = 0; sx < 4; ++sx)
      {
        dx = (long long)x * 8 + sx * 2 + 1 - (long long)width * 4;
        dy = (long long)y * 8 + sy * 2 + 1 - (long long)height * 4;
        if (dx * dx + dy * dy <= radius * radius)
          ++inside;
      }
    if (c == alphaChannel || alphaChannel < 0)
      return (unsigned int)(inside * 65535 / 16);
    return inside ? (nextRandom() & 0xFFFF) : 0;
  }
  case 4:
    return c == 0 ? 0 : 65535;
  case 5:
    return x == width / 2 && y == height / 2 ? 65535 : 0;
  case 6:
    return ((x / 3) & 1) ? 60000 : 5000;
  default:
    return c == alphaChannel ? 0 : nextRandom() & 0xFFFF;
  }
}

/* GUARD bytes before and after an image's rows; past an input's, TAIL more. */
#define GUARD 64
#define TAIL 4096

/* One call. Its output: guard bytes, outH rows of outStride bytes (the image's at outOffset in each), guard
   bytes. */
typedef struct
{
  const char* name;
  int api;
  stbir_datatype type;
  stbir_colorspace space;
  int channels;
  int alpha;
  int flags;
  stbir_filter hFilter;
  stbir_filter vFilter;
  stbir_edge hEdge;
  stbir_edge vEdge;
  int inW;
  int inH;
  int outW;
  int outH;
  int inStride;    /* bytes, 0 for the library's (packed); padding is filled with a pattern */
  int outStride;   /* bytes, 0 for the library's */
  float p[4];      /* subpixel: x scale, y scale, x offset, y offset; region: s0, t0, s1, t1 */
  int context;     /* 0 none (malloc), 1 a context of contextSize (0: the arena's whole), 2 a context too small */
  size_t contextSize;
  int pattern;
  /* the output inside a larger image, as AtlasBuilder's: its rows that long and that many, the output at x y */
  int frameW;
  int frameH;
  int frameX;
  int frameY;
} Case;

static int pixelBytes(const Case* call)
{
  return call->channels * typeSizes[call->type];
}

/* Writes a value16 as the call's type at p (pattern 7's floats from -0.5 to 1.5). The alpha channel of 32-bit sRGB
   that is not in the color space stays below a quarter: the library rounds it through an int, which a value
   over half overflows. */
static void store(const Case* call, unsigned char* p, unsigned int value, int isAlpha)
{
  if (call->type == STBIR_TYPE_UINT32 && call->space == STBIR_COLORSPACE_SRGB && isAlpha &&
      !(call->flags & STBIR_FLAG_ALPHA_USES_COLORSPACE))
    value >>= 2;
  switch (call->type)
  {
  case STBIR_TYPE_UINT8:
    *p = (unsigned char)(value >> 8);
    break;
  case STBIR_TYPE_UINT16:
  {
    unsigned short v = (unsigned short)value;
    memcpy(p, &v, 2);
    break;
  }
  case STBIR_TYPE_UINT32:
  {
    unsigned int v = value * 65537u;
    memcpy(p, &v, 4);
    break;
  }
  default:
  {
    float v = call->pattern == 7 ? (float)value / 65535.0f * 2.0f - 0.5f : (float)value / 65535.0f;
    memcpy(p, &v, 4);
    break;
  }
  }
}

/* The input image: guard bytes, its rows (the padding of a longer row filled too), and a tail. */
static unsigned char* makeInput(const Case* call, int* stride)
{
  int rowBytes = call->inW * pixelBytes(call);
  int s = call->inStride ? call->inStride : rowBytes;
  size_t size = GUARD + (size_t)s * call->inH + TAIL;
  unsigned char* buffer = (unsigned char*)malloc(size);
  unsigned char* image = buffer + GUARD;
  int x, y, c;
  memset(buffer, 0x5A, size);
  for (y = 0; y < call->inH; ++y)
    for (x = 0; x < call->inW; ++x)
      for (c = 0; c < call->channels; ++c)
        store(call, image + (size_t)y * s + (size_t)(x * call->channels + c) * typeSizes[call->type],
              value16(call->pattern, x, y, c, call->inW, call->inH, call->alpha), c == call->alpha);
  *stride = s;
  return buffer;
}

static unsigned int bitsOfFloat(float value)
{
  unsigned int bits;
  memcpy(&bits, &value, 4);
  return bits;
}

/* A channel's value at p, as text: an integer's in decimal, a float's bits in hexadecimal. */
static int printValue(char* out, const Case* call, const unsigned char* p)
{
  switch (call->type)
  {
  case STBIR_TYPE_UINT8:
    return sprintf(out, " %u", *p);
  case STBIR_TYPE_UINT16:
  {
    unsigned short v;
    memcpy(&v, p, 2);
    return sprintf(out, " %u", v);
  }
  case STBIR_TYPE_UINT32:
  {
    unsigned int v;
    memcpy(&v, p, 4);
    return sprintf(out, " %u", v);
  }
  default:
  {
    float v;
    memcpy(&v, p, 4);
    return sprintf(out, " %08x", bitsOfFloat(v));
  }
  }
}

static int runCount;

/* Runs the call and prints its line. */
static int run(const Case* call)
{
  int inStride;
  unsigned char* input = makeInput(call, &inStride);
  int bytes = pixelBytes(call);
  int frameW = call->frameW ? call->frameW : call->outW;
  int frameH = call->frameH ? call->frameH : call->outH;
  int outRow = call->outStride ? call->outStride : frameW * bytes;
  size_t outSize = (size_t)outRow * frameH;
  unsigned char* outBuffer = (unsigned char*)malloc(GUARD + outSize + GUARD);
  unsigned char* frame = outBuffer + GUARD;
  unsigned char* output = frame + (size_t)call->frameY * outRow + (size_t)call->frameX * bytes;
  /* (the stride given to the library: the frame's row for a frame, else the call's) */
  int outStride = call->frameW ? outRow : call->outStride;
  AllocContext context;
  void* contextArgument = NULL;
  int result = 0;
  int changedOutside = 0;
  int arenaOverrun = 0;
  int x, y, i;
  char text[2048];
  int length;
  unsigned long long hash;
  memset(outBuffer, 0xA5, GUARD + outSize + GUARD);
  context.memory = arena;
  context.size = call->contextSize ? call->contextSize : ARENA_SIZE - ARENA_CHECK;
  context.usedSize = 0;
  if (call->context)
    contextArgument = &context;
  requested = 0;
  allocations = 0;
  granted = 0;
  frees = 0;
  switch (call->api)
  {
  case 0:
    result = stbir_resize(input + GUARD, call->inW, call->inH, call->inStride, output, call->outW, call->outH,
                          outStride, call->type, call->channels, call->alpha, call->flags, call->hEdge, call->vEdge,
                          call->hFilter, call->vFilter, call->space, contextArgument);
    break;
  case 1:
    result = stbir_resize_subpixel(input + GUARD, call->inW, call->inH, call->inStride, output, call->outW,
                                   call->outH, outStride, call->type, call->channels, call->alpha, call->flags,
                                   call->hEdge, call->vEdge, call->hFilter, call->vFilter, call->space,
                                   contextArgument, call->p[0], call->p[1], call->p[2], call->p[3]);
    break;
  case 2:
    result = stbir_resize_region(input + GUARD, call->inW, call->inH, call->inStride, output, call->outW,
                                 call->outH, outStride, call->type, call->channels, call->alpha, call->flags,
                                 call->hEdge, call->vEdge, call->hFilter, call->vFilter, call->space,
                                 contextArgument, call->p[0], call->p[1], call->p[2], call->p[3]);
    break;
  case 3:
    result = stbir_resize_uint8(input + GUARD, call->inW, call->inH, call->inStride, output, call->outW, call->outH,
                                outStride, call->channels);
    break;
  case 4:
    result = stbir_resize_float((const float*)(input + GUARD), call->inW, call->inH, call->inStride,
                                (float*)output, call->outW, call->outH, outStride, call->channels);
    break;
  case 5:
    result = stbir_resize_uint8_srgb(input + GUARD, call->inW, call->inH, call->inStride, output, call->outW,
                                     call->outH, outStride, call->channels, call->alpha, call->flags);
    break;
  case 6:
    result = stbir_resize_uint8_srgb_edgemode(input + GUARD, call->inW, call->inH, call->inStride, output,
                                              call->outW, call->outH, outStride, call->channels, call->alpha,
                                              call->flags, call->hEdge);
    break;
  case 7:
    result = stbir_resize_uint8_generic(input + GUARD, call->inW, call->inH, call->inStride, output, call->outW,
                                        call->outH, outStride, call->channels, call->alpha, call->flags,
                                        call->hEdge, call->hFilter, call->space, contextArgument);
    break;
  case 8:
    result = stbir_resize_uint16_generic((const stbir_uint16*)(input + GUARD), call->inW, call->inH,
                                         call->inStride, (stbir_uint16*)output, call->outW, call->outH, outStride,
                                         call->channels, call->alpha, call->flags, call->hEdge, call->hFilter,
                                         call->space, contextArgument);
    break;
  default:
    result = stbir_resize_float_generic((const float*)(input + GUARD), call->inW, call->inH, call->inStride,
                                        (float*)output, call->outW, call->outH, outStride, call->channels,
                                        call->alpha, call->flags, call->hEdge, call->hFilter, call->space,
                                        contextArgument);
    break;
  }
  /* the bytes outside the output image: the guards, the rows' padding and a frame's margin */
  for (i = 0; i < GUARD; ++i)
    changedOutside += (outBuffer[i] != 0xA5) + (frame[outSize + i] != 0xA5);
  for (y = 0; y < frameH; ++y)
    for (x = 0; x < outRow; ++x)
    {
      int inImage = y >= call->frameY && y < call->frameY + call->outH && x >= call->frameX * bytes &&
                    x < (call->frameX + call->outW) * bytes;
      if (!inImage && frame[(size_t)y * outRow + x] != 0xA5)
        ++changedOutside;
    }
  if (call->context)
  {
    for (i = 0; i < ARENA_CHECK; ++i)
      if (arena[context.usedSize + i] != 0xC3)
        ++arenaOverrun;
    memset(arena, 0xC3, context.usedSize + ARENA_CHECK);
  }
  hash = hashBytes(FNV_START, outBuffer, GUARD + outSize + GUARD);
  length = sprintf(text, "%d %s: %s %s c%d a%d f%d %s/%s %s/%s %dx%d -> %dx%d", runCount, call->name,
                   apiNames[call->api], typeNames[call->type], call->channels, call->alpha, call->flags,
                   filterNames[call->hFilter], filterNames[call->vFilter], edgeNames[call->hEdge],
                   edgeNames[call->vEdge], call->inW, call->inH, call->outW, call->outH);
  if (call->inStride || call->outStride || call->frameW)
    length += sprintf(text + length, " (strides %d %d)", inStride, outRow);
  if (call->api == 1 || call->api == 2)
    length += sprintf(text + length, " (%08x %08x %08x %08x)", bitsOfFloat(call->p[0]), bitsOfFloat(call->p[1]),
                      bitsOfFloat(call->p[2]), bitsOfFloat(call->p[3]));
  length += sprintf(text + length, ": result %d, asked %lu", result, (unsigned long)requested);
  if (call->context)
    length += sprintf(text + length, " (context, used %lu of %lu)", (unsigned long)context.usedSize,
                      (unsigned long)context.size);
  if (allocations != 1 || granted != 1 || frees != granted)
    length += sprintf(text + length, " (allocations %d, given %d, frees %d)", allocations, granted, frees);
  length += sprintf(text + length, ", hash %016llx", hash);
  if (changedOutside)
    length += sprintf(text + length, ", %d bytes outside changed", changedOutside);
  if (arenaOverrun)
    length += sprintf(text + length, ", %d bytes past the context's memory changed", arenaOverrun);
  if (call->outW * call->outH * call->channels <= 48)
  {
    length += sprintf(text + length, ":");
    for (y = 0; y < call->outH; ++y)
      for (x = 0; x < call->outW * call->channels; ++x)
      {
        int rowBytes = call->frameW ? outRow : (call->outStride ? call->outStride : call->outW * bytes);
        length += printValue(text + length, call,
                             output + (size_t)y * rowBytes + (size_t)x * typeSizes[call->type]);
      }
  }
  puts(text);
  ++runCount;
  free(input);
  free(outBuffer);
  return result;
}

/* A call's defaults: the full API, 8 bits linear, no alpha channel, the default filters, clamped edges, packed
   rows, no context, noise. */
static Case defaultCase(const char* name, int inW, int inH, int outW, int outH)
{
  Case call;
  memset(&call, 0, sizeof call);
  call.name = name;
  call.api = 0;
  call.type = STBIR_TYPE_UINT8;
  call.space = STBIR_COLORSPACE_LINEAR;
  call.channels = 4;
  call.alpha = -1;
  call.flags = 0;
  call.hFilter = STBIR_FILTER_DEFAULT;
  call.vFilter = STBIR_FILTER_DEFAULT;
  call.hEdge = STBIR_EDGE_CLAMP;
  call.vEdge = STBIR_EDGE_CLAMP;
  call.inW = inW;
  call.inH = inH;
  call.outW = outW;
  call.outH = outH;
  return call;
}

/* ---- The game's two ways ---- */

/* AtlasBuilder: a sprite's alpha (copied out of the atlas, one channel) scaled by its pre-scale into an image
   with a margin of 8, the scratch memory as large as AtlasBuilder makes it. */
static void atlas(void)
{
  static const int sizes[][2] = {{8, 8}, {13, 7}, {32, 32}, {64, 48}, {1, 9}, {9, 1}, {100, 37}, {128, 128},
                                 {3, 3}, {47, 61}};
  static const float scales[] = {1.0f, 0.5f, 0.25f, 0.75f, 0.6f, 0.33f, 0.125f, 1.5f, 2.0f, 0.9f};
  int s, k, pattern;
  for (s = 0; s < (int)(sizeof sizes / sizeof sizes[0]); ++s)
    for (k = 0; k < (int)(sizeof scales / sizeof scales[0]); ++k)
      for (pattern = 0; pattern < 4; ++pattern)
      {
        int sourceWidth = sizes[s][0];
        int sourceHeight = sizes[s][1];
        int width = (int)(sourceWidth * scales[k]);
        int height = (int)(sourceHeight * scales[k]);
        int sdfMargin = 8;
        size_t sourcePixels = (size_t)sourceWidth * sourceHeight;
        size_t outPixels = (size_t)(width + 2 * sdfMargin) * (height + 2 * sdfMargin);
        size_t scratchMemorySize = (sourcePixels > outPixels ? sourcePixels : outPixels) * 4 * 4;
        Case call = defaultCase("atlas", sourceWidth, sourceHeight, width, height);
        if (width == 0 || height == 0)
          continue;
        if (scratchMemorySize < 4096)
          scratchMemorySize = 4096;
        call.api = 7;
        call.channels = 1;
        call.pattern = pattern == 0 ? 3 : pattern == 1 ? 2 : pattern == 2 ? 1 : 0;
        call.context = 1;
        call.contextSize = scratchMemorySize;
        call.frameW = width + 2 * sdfMargin;
        call.frameH = height + 2 * sdfMargin;
        call.frameX = sdfMargin;
        call.frameY = sdfMargin;
        run(&call);
      }
}

/* The loading screen's company logo: RGBA, scaled by the logo's scale, no context. */
static void logo(void)
{
  static const int sizes[][2] = {{64, 32}, {37, 19}, {200, 100}, {5, 5}};
  static const float scales[] = {0.5f, 0.75f, 0.8f, 1.25f, 1.5f, 2.0f, 0.3f, 1.1f};
  int s, k, pattern;
  for (s = 0; s < (int)(sizeof sizes / sizeof sizes[0]); ++s)
    for (k = 0; k < (int)(sizeof scales / sizeof scales[0]); ++k)
      for (pattern = 0; pattern < 3; ++pattern)
      {
        int width = (int)(sizes[s][0] * scales[k]);
        int height = (int)(sizes[s][1] * scales[k]);
        Case call = defaultCase("logo", sizes[s][0], sizes[s][1], width, height);
        call.api = 7;
        call.channels = 4;
        call.pattern = pattern == 0 ? 3 : pattern == 1 ? 1 : 0;
        call.outStride = width * 4;
        run(&call);
      }
}

/* ---- Types, color spaces, channels and alpha ---- */

static const int resizes[][4] = {{7, 5, 19, 13}, {23, 17, 6, 5}, {9, 9, 9, 9}, {5, 21, 17, 6}, {21, 5, 6, 17}};

static void types(void)
{
  static const int channelCounts[] = {1, 2, 3, 4, 5, 8, 64};
  int type, space, k, mode, r;
  for (type = 0; type < 4; ++type)
    for (space = 0; space < 2; ++space)
      for (k = 0; k < (int)(sizeof channelCounts / sizeof channelCounts[0]); ++k)
        for (mode = 0; mode < 6; ++mode)
          for (r = 0; r < (int)(sizeof resizes / sizeof resizes[0]); ++r)
          {
            Case call = defaultCase("types", resizes[r][0], resizes[r][1], resizes[r][2], resizes[r][3]);
            int channels = channelCounts[k];
            call.type = (stbir_datatype)type;
            call.space = (stbir_colorspace)space;
            call.channels = channels;
            /* modes: no alpha; alpha last with no flag, premultiplied, in the color space, both; alpha first */
            if (mode == 0)
              call.alpha = -1;
            else if (mode < 5)
            {
              call.alpha = channels - 1;
              call.flags = mode - 1;
            }
            else
              call.alpha = 0;
            if (mode != 0 && channels == 1 && mode != 1)
              continue;
            call.pattern = (type + space + k + mode + r) % PATTERNS;
            if (call.pattern == 7 && type != STBIR_TYPE_FLOAT)
              call.pattern = 3;
            call.context = r & 1;
            run(&call);
          }
}

/* ---- Filters and edges ---- */

/* The margin, in pixels, the library decodes beyond an axis of the image at that scale (at most: a support of
   2). */
static int marginOf(float scale)
{
  if (scale > 1)
    return 2;
  return ((int)(4.0f / scale) + 1) / 2 + 1;
}

/* Whether a reflected edge stays inside the image along an axis. */
static int reflectFits(int in, int out)
{
  return in > marginOf((float)out / in) + 1;
}

/* Whether the library's checks of its coefficients pass for that filter along an axis of in pixels made out (see
   the top). */
static int filterFits(stbir_filter filter, int in, int out)
{
  int whole = in % out == 0 || out % in == 0;
  switch (filter)
  {
  case STBIR_FILTER_BOX:
    return whole;
  case STBIR_FILTER_TRIANGLE:
    return out > in || whole;
  case STBIR_FILTER_CATMULLROM:
    return out >= in || in < out * 6;
  default:
    return 1;
  }
}

static void filters(void)
{
  static const int sizes[][4] = {{6, 5, 17, 14}, {40, 36, 10, 12}, {6, 36, 23, 12}};
  int s, hf, vf, he, ve;
  for (s = 0; s < 3; ++s)
    for (hf = 0; hf < 6; ++hf)
      for (vf = 0; vf < 6; ++vf)
        for (he = 1; he <= 4; ++he)
          for (ve = 1; ve <= 4; ++ve)
          {
            Case call = defaultCase("filters", sizes[s][0], sizes[s][1], sizes[s][2], sizes[s][3]);
            call.hFilter = (stbir_filter)hf;
            call.vFilter = (stbir_filter)vf;
            call.hEdge = (stbir_edge)he;
            call.vEdge = (stbir_edge)ve;
            if (call.hEdge == STBIR_EDGE_REFLECT && !reflectFits(call.inW, call.outW))
              continue;
            if (call.vEdge == STBIR_EDGE_REFLECT && !reflectFits(call.inH, call.outH))
              continue;
            if (!filterFits(call.hFilter, call.inW, call.outW) || !filterFits(call.vFilter, call.inH, call.outH))
              continue;
            call.alpha = 3;
            call.pattern = 3;
            run(&call);
          }
  /* one channel of floats, each filter pair, clamped */
  for (s = 0; s < 3; ++s)
    for (hf = 0; hf < 6; ++hf)
      for (vf = 0; vf < 6; ++vf)
      {
        Case call = defaultCase("filters float", sizes[s][0], sizes[s][1], sizes[s][2], sizes[s][3]);
        call.type = STBIR_TYPE_FLOAT;
        call.channels = 1;
        call.hFilter = (stbir_filter)hf;
        call.vFilter = (stbir_filter)vf;
        if (!filterFits(call.hFilter, call.inW, call.outW) || !filterFits(call.vFilter, call.inH, call.outH))
          continue;
        call.pattern = (hf + vf) & 1 ? 7 : 2;
        run(&call);
      }
}

/* ---- Subpixel scales, regions and strides ---- */

static void transforms(void)
{
  static const float regions[][4] = {{0.25f, 0.25f, 0.75f, 0.75f}, {0.1f, 0.3f, 0.6f, 0.9f}, {0, 0, 0.5f, 1},
                                     {0.5f, 0.5f, 1, 1}, {0.375f, 0, 0.625f, 0.125f}, {0, 0, 1, 1}};
  /* x scale over output/input, y scale over it, x offset, y offset (in output pixels) */
  static const float subpixels[][4] = {{1, 1, 0, 0}, {1.25f, 1.0625f, 0.5f, 0.25f}, {1.5f, 2, 1.75f, 0},
                                       {1, 1.125f, 0, 0.375f}, {2.5f, 3, 4, 2.5f}};
  static const int sizes[][4] = {{16, 12, 32, 24}, {40, 30, 10, 8}, {9, 9, 31, 7}};
  int r, s, type, k;
  for (s = 0; s < 3; ++s)
    for (type = 0; type < 4; ++type)
    {
      for (r = 0; r < (int)(sizeof regions / sizeof regions[0]); ++r)
      {
        Case call = defaultCase("region", sizes[s][0], sizes[s][1], sizes[s][2], sizes[s][3]);
        call.api = 2;
        call.type = (stbir_datatype)type;
        call.channels = 2 + type % 3;
        call.alpha = type == 2 ? -1 : 1;
        for (k = 0; k < 4; ++k)
          call.p[k] = regions[r][k];
        call.pattern = 1 + r % 3;
        call.context = r & 1;
        run(&call);
      }
      for (r = 0; r < (int)(sizeof subpixels / sizeof subpixels[0]); ++r)
      {
        Case call = defaultCase("subpixel", sizes[s][0], sizes[s][1], sizes[s][2], sizes[s][3]);
        float xScale = (float)call.outW / call.inW * subpixels[r][0];
        float yScale = (float)call.outH / call.inH * subpixels[r][1];
        /* (an offset that keeps the sampled range inside the input: at most its scaled size less the output's) */
        float xRoom = xScale * call.inW - call.outW;
        float yRoom = yScale * call.inH - call.outH;
        if (xRoom < 0)
          xRoom = 0;
        if (yRoom < 0)
          yRoom = 0;
        call.api = 1;
        call.type = (stbir_datatype)type;
        call.channels = 1 + (type + r) % 4;
        call.alpha = call.channels > 1 ? 0 : -1;
        call.p[0] = xScale;
        call.p[1] = yScale;
        call.p[2] = subpixels[r][2] < xRoom ? subpixels[r][2] : xRoom;
        call.p[3] = subpixels[r][3] < yRoom ? subpixels[r][3] : yRoom;
        call.space = (stbir_colorspace)(r & 1);
        call.pattern = r % 4;
        call.context = 1;
        run(&call);
      }
    }
  /* rows longer than the image, in the input, the output and both */
  for (type = 0; type < 4; ++type)
    for (s = 0; s < 3; ++s)
      for (k = 1; k < 4; ++k)
      {
        Case call = defaultCase("strides", sizes[s][0], sizes[s][1], sizes[s][2], sizes[s][3]);
        call.type = (stbir_datatype)type;
        call.channels = 3;
        if (k & 1)
          call.inStride = (call.inW * 3 + 5) * typeSizes[type];
        if (k & 2)
          call.outStride = (call.outW * 3 + 7) * typeSizes[type];
        call.pattern = 0;
        run(&call);
      }
  /* a stride given as the row's own length */
  {
    Case call = defaultCase("strides", 11, 7, 5, 13);
    call.inStride = 11 * 4;
    call.outStride = 5 * 4;
    run(&call);
  }
}

/* ---- The easy and medium APIs ---- */

static void apis(void)
{
  static const int sizes[][4] = {{12, 10, 30, 25}, {31, 29, 8, 9}, {1, 1, 4, 3}, {4, 3, 1, 1}, {1, 5, 3, 1}};
  int s, channels, alpha, edge;
  for (s = 0; s < 5; ++s)
    for (channels = 1; channels <= 4; ++channels)
    {
      Case call = defaultCase("easy", sizes[s][0], sizes[s][1], sizes[s][2], sizes[s][3]);
      call.channels = channels;
      call.api = 3;
      call.pattern = 3;
      run(&call);
      call.api = 4;
      call.type = STBIR_TYPE_FLOAT;
      call.pattern = 7;
      run(&call);
      call.type = STBIR_TYPE_UINT8;
      call.pattern = 3;
      for (alpha = -1; alpha < channels; alpha += channels)
      {
        call.alpha = alpha;
        call.api = 5;
        call.flags = 0;
        run(&call);
        call.flags = STBIR_FLAG_ALPHA_PREMULTIPLIED;
        run(&call);
        for (edge = 1; edge <= 4; ++edge)
        {
          call.api = 6;
          call.flags = 0;
          call.hEdge = (stbir_edge)edge;
          call.vEdge = (stbir_edge)edge;
          if (edge == STBIR_EDGE_REFLECT && (!reflectFits(call.inW, call.outW) || !reflectFits(call.inH, call.outH)))
            continue;
          run(&call);
        }
        call.hEdge = STBIR_EDGE_CLAMP;
        call.vEdge = STBIR_EDGE_CLAMP;
      }
    }
  for (s = 0; s < 5; ++s)
    for (channels = 1; channels <= 4; ++channels)
    {
      Case call = defaultCase("medium", sizes[s][0], sizes[s][1], sizes[s][2], sizes[s][3]);
      call.channels = channels;
      call.alpha = channels - 1;
      call.flags = channels & 1 ? 0 : STBIR_FLAG_ALPHA_USES_COLORSPACE;
      call.hFilter = (stbir_filter)(1 + (s + channels) % 5);
      /* (the medium API's filter is both axes') */
      if (!filterFits(call.hFilter, call.inW, call.outW) || !filterFits(call.hFilter, call.inH, call.outH))
        call.hFilter = STBIR_FILTER_MITCHELL;
      call.space = (stbir_colorspace)(channels & 1);
      call.hEdge = (stbir_edge)(1 + (s + channels) % 4);
      if (call.hEdge == STBIR_EDGE_REFLECT && (!reflectFits(call.inW, call.outW) || !reflectFits(call.inH, call.outH)))
        call.hEdge = STBIR_EDGE_WRAP;
      call.pattern = 3;
      call.context = s & 1;
      call.api = 7;
      run(&call);
      call.api = 8;
      call.type = STBIR_TYPE_UINT16;
      run(&call);
      call.api = 9;
      call.type = STBIR_TYPE_FLOAT;
      run(&call);
    }
}

/* ---- Calls the library refuses ---- */

static void refused(void)
{
  Case call = defaultCase("refused", 20, 16, 7, 9);
  size_t needed;
  /* a context one byte too small: the allocation fails */
  call.api = 7;
  call.channels = 1;
  call.context = 1;
  call.pattern = 3;
  run(&call);
  needed = requested;
  call.contextSize = needed - 1;
  run(&call);
  call.contextSize = needed;
  run(&call);
  /* an alpha channel past the channels, with both flags (with either missing it is an assert) */
  call = defaultCase("refused", 8, 8, 16, 16);
  call.channels = 3;
  call.alpha = 3;
  call.flags = STBIR_FLAG_ALPHA_PREMULTIPLIED | STBIR_FLAG_ALPHA_USES_COLORSPACE;
  run(&call);
  call.alpha = 2;
  run(&call);
}

/* ---- Random small configurations ---- */

static void randomCalls(int count)
{
  int i;
  for (i = 0; i < count; ++i)
  {
    /* (each draw a statement of its own: the order C evaluates arguments in is unspecified) */
    int inW = between(1, 24);
    int inH = between(1, 24);
    int outW = between(1, 24);
    int outH = between(1, 24);
    Case call = defaultCase("random", inW, inH, outW, outH);
    int kind = between(0, 9);
    call.type = (stbir_datatype)between(0, 3);
    call.space = (stbir_colorspace)between(0, 1);
    call.channels = between(1, 6);
    call.alpha = between(-1, call.channels - 1);
    call.flags = between(0, 3);
    call.hFilter = (stbir_filter)between(0, 5);
    call.vFilter = (stbir_filter)between(0, 5);
    call.hEdge = (stbir_edge)between(1, 4);
    call.vEdge = (stbir_edge)between(1, 4);
    if (call.hEdge == STBIR_EDGE_REFLECT && !reflectFits(call.inW, call.outW))
      call.hEdge = STBIR_EDGE_CLAMP;
    if (call.vEdge == STBIR_EDGE_REFLECT && !reflectFits(call.inH, call.outH))
      call.vEdge = STBIR_EDGE_CLAMP;
    if (!filterFits(call.hFilter, call.inW, call.outW))
      call.hFilter = STBIR_FILTER_DEFAULT;
    if (!filterFits(call.vFilter, call.inH, call.outH))
      call.vFilter = STBIR_FILTER_DEFAULT;
    call.pattern = between(0, PATTERNS - 1);
    if (call.pattern == 7 && call.type != STBIR_TYPE_FLOAT)
      call.pattern = 0;
    call.context = between(0, 1);
    if (between(0, 3) == 0)
      call.inStride = (call.inW * call.channels + between(1, 5)) * typeSizes[call.type];
    if (between(0, 3) == 0)
      call.outStride = (call.outW * call.channels + between(1, 5)) * typeSizes[call.type];
    if (kind == 0)
    {
      /* a region: up to 3/8 off each side */
      call.api = 2;
      call.p[0] = between(0, 3) / 8.0f;
      call.p[1] = between(0, 3) / 8.0f;
      call.p[2] = 1 - between(0, 3) / 8.0f;
      call.p[3] = 1 - between(0, 3) / 8.0f;
      call.hEdge = call.hEdge == STBIR_EDGE_REFLECT ? STBIR_EDGE_CLAMP : call.hEdge;
      call.vEdge = call.vEdge == STBIR_EDGE_REFLECT ? STBIR_EDGE_CLAMP : call.vEdge;
      call.hFilter = call.hFilter & 1 ? STBIR_FILTER_CUBICBSPLINE : STBIR_FILTER_MITCHELL;
      call.vFilter = call.vFilter & 1 ? STBIR_FILTER_CUBICBSPLINE : STBIR_FILTER_MITCHELL;
    }
    else if (kind == 1)
    {
      /* a subpixel scale up to 1.25 times the sizes' and an offset that stays inside the input */
      float xScale = (float)call.outW / call.inW * (1 + between(0, 4) / 16.0f);
      float yScale = (float)call.outH / call.inH * (1 + between(0, 4) / 16.0f);
      float xRoom = xScale * call.inW - call.outW;
      float yRoom = yScale * call.inH - call.outH;
      if (xRoom < 0)
        xRoom = 0;
      if (yRoom < 0)
        yRoom = 0;
      call.api = 1;
      call.p[0] = xScale;
      call.p[1] = yScale;
      call.p[2] = xRoom * between(0, 4) / 4;
      call.p[3] = yRoom * between(0, 4) / 4;
      call.hEdge = call.hEdge == STBIR_EDGE_REFLECT ? STBIR_EDGE_CLAMP : call.hEdge;
      call.vEdge = call.vEdge == STBIR_EDGE_REFLECT ? STBIR_EDGE_CLAMP : call.vEdge;
      call.hFilter = call.hFilter & 1 ? STBIR_FILTER_CUBICBSPLINE : STBIR_FILTER_MITCHELL;
      call.vFilter = call.vFilter & 1 ? STBIR_FILTER_CUBICBSPLINE : STBIR_FILTER_MITCHELL;
    }
    run(&call);
  }
}

int main(void)
{
  arena = (unsigned char*)malloc(ARENA_SIZE);
  memset(arena, 0xC3, ARENA_SIZE);
  atlas();
  logo();
  types();
  filters();
  transforms();
  apis();
  refused();
  randomCalls(1500);
  free(arena);
  return 0;
}
