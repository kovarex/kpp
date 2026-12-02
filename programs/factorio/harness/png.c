/* libpng's differential harness (docs/path-to-factorio.md, "Converting the C libraries"): built once with the C
   library and once converted with it (the C build with zlib's C build; the converted one with the converted zlib,
   the scoped library it uses), it must print the same bytes. libpng is the game's PNG reader on Linux and FreeBSD
   (PngLoad's preloadPng, which SpriteLoaders calls for every sprite sheet). It runs:
   - libpng's version and its integer helpers (png_save_uint_32, png_get_uint_31, png_sig_cmp, png_get_int_32), and
     cHRM's end points as XYZ (of a white point the primaries cannot make too);
   - the writer, into memory (png_set_write_fn), over every color type and bit depth, interlaced and not, at each
     filter and zlib level, strategy, window and memory level, with a row callback and a flush every few rows;
     each image read back as written (png_read_png, PNG_TRANSFORM_IDENTITY) and compared with what was written;
   - the sequential reader with each transform (expand, strip and scale 16 to 8, gray to RGB, RGB to gray, BGR,
     swapped and inverted alpha, inverted gray, packing, byte swap, filler, shift, 16-bit expansion, gamma,
     background, alpha modes, quantize, a user transform) over every written image, row by row
     (png_read_row with png_set_interlace_handling) and whole (png_read_image), printing the rows' hash;
   - the write transforms (BGR, inverted gray, swapped bytes, swapped and inverted alpha, swapped packing, shift)
     through png_write_png, over each kind of image, interlaced and not, each read back;
   - the progressive reader (png_process_data) fed in pieces of 1, 7, 64, 1000 bytes and whole, its rows
     combined (png_progressive_combine_row), and stopped early (png_process_data_pause, png_process_data_skip);
   - the simplified API (png_image_begin_read_from_memory, png_image_finish_read into every format, with a
     background and colormaps, sRGB and linear, top-down and bottom-up; png_image_write_to_memory of each format back);
   - every ancillary chunk written and read back (gAMA, cHRM, sRGB, iCCP, sBIT, bKGD, hIST, tRNS, pHYs, oFFs,
     pCAL, sCAL, tIME, tEXt, zTXt, iTXt, sPLT, eXIf, cICP, cLLI, mDCV, unknown chunks kept and given to a user
     chunk callback), at the ends of their ranges (each rendering intent, every bit significant, the 31st of December
     and a leap second, a keyword of one character), with what libpng mends or refuses (keywords of spaces and
     characters a keyword may not hold, ICC profiles whose tags lie outside them or off their alignment), and
     png_convert_to_rfc1123_buffer;
   - libpng's errors through longjmp (png_jmpbuf): a bad signature, CRC errors (each png_set_crc_action), a
     truncated stream, a bad IHDR (a bit depth, color type 1), an empty PLTE, an interlaced image whose last IDAT's CRC
     is wrong read as PngLoad reads (no png_read_end), the user limits, a broken zlib stream, a tRNS gray level
     out of range, a palette index past the palette (written and read), a palette too long for its depth, a pCAL of 256
     parameters, MNG's features in a PNG, warnings (one longer than libpng's messages) and benign errors, and the
     simplified API's error message;
   - libpng's memory through counting malloc and free functions (png_create_read_struct_2): every allocation is
     given back, and the counts are printed;
   - every PNG the list file names (one path per line, the game's sprites), read as PngLoad reads it (RGBA8 by
     strip_16, expand, gray_to_rgb and add_alpha, png_read_image and no png_read_end) and through the simplified API,
     printing each image's hash.

     png [LISTFILE] > output.txt */
#include <png/png.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* (zlib's gz functions, which the converted zlib holds with the rest, call unistd.h's lseek, read, write and close:
   on Linux the game's code imports it, and so does this program) */
#include <unistd.h>

static unsigned long long state = 0x9E3779B97F4A7C15ull;
static unsigned int nextRandom(void)
{
  state ^= state << 13;
  state ^= state >> 7;
  state ^= state << 17;
  return (unsigned int)(state >> 16);
}

static unsigned long long hashBytes(unsigned long long hash, const void* data, size_t length)
{
  const unsigned char* bytes = (const unsigned char*)data;
  for (size_t i = 0; i < length; ++i)
  {
    hash ^= bytes[i];
    hash *= 1099511628211ull;
  }
  return hash;
}
#define HASH_START 14695981039346656037ull

/* libpng's memory, counted */
typedef struct
{
  long allocations;
  long frees;
  long live;
  size_t bytes;
} Counts;
static Counts counts;

static png_voidp countingMalloc(png_structp png, png_alloc_size_t size)
{
  Counts* c = (Counts*)png_get_mem_ptr(png);
  void* p = malloc(size);
  if (!p)
    return NULL;
  c->allocations++;
  c->live++;
  c->bytes += size;
  return p;
}

static void countingFree(png_structp png, png_voidp p)
{
  Counts* c = (Counts*)png_get_mem_ptr(png);
  if (!p)
    return;
  c->frees++;
  c->live--;
  free(p);
}

static void printCounts(const char* what)
{
  printf("  memory %s: %ld allocations, %ld frees, %ld live, %lu bytes\n", what, counts.allocations, counts.frees, counts.live,
         (unsigned long)counts.bytes);
  memset(&counts, 0, sizeof counts);
}

/* errors and warnings: printed, then back to the caller's setjmp */
static int quiet = 0;
static void harnessError(png_structp png, png_const_charp message)
{
  printf("  error: %s\n", message);
  png_longjmp(png, 1);
}

static void harnessWarning(png_structp png, png_const_charp message)
{
  (void)png;
  if (!quiet)
    printf("  warning: %s\n", message);
}

/* a PNG in memory */
typedef struct
{
  unsigned char* data;
  size_t size;
  size_t capacity;
  size_t position;
  int flushes;
} Memory;

static void memoryAppend(Memory* m, const void* data, size_t length)
{
  if (length == 0)
    return;
  if (m->size + length > m->capacity)
  {
    size_t capacity = m->capacity * 2 + length + 64;
    unsigned char* grown = (unsigned char*)realloc(m->data, capacity);
    if (!grown)
      abort();
    m->data = grown;
    m->capacity = capacity;
  }
  memcpy(m->data + m->size, data, length);
  m->size += length;
}

static void memoryWrite(png_structp png, png_bytep data, size_t length)
{
  memoryAppend((Memory*)png_get_io_ptr(png), data, length);
}

static void memoryFlush(png_structp png)
{
  Memory* m = (Memory*)png_get_io_ptr(png);
  m->flushes++;
}

static void memoryRead(png_structp png, png_bytep data, size_t length)
{
  Memory* m = (Memory*)png_get_io_ptr(png);
  if (length > m->size - m->position)
    png_error(png, "harness: read past the end of the data");
  memcpy(data, m->data + m->position, length);
  m->position += length;
}

static void memoryFree(Memory* m)
{
  free(m->data);
  memset(m, 0, sizeof *m);
}

/* An image as written: its header and rows (packed as PNG packs them). */
typedef struct
{
  png_uint_32 width;
  png_uint_32 height;
  int bitDepth;
  int colorType;
  int interlace;
  size_t rowBytes;
  unsigned char* pixels;
  png_color palette[256];
  int paletteSize;
  png_byte paletteAlpha[256];
  int alphaSize;
  png_color_16 transparent; /* a gray or RGB image's tRNS */
  int hasTransparent;
} Image;

static int channelsOf(int colorType)
{
  switch (colorType)
  {
    case PNG_COLOR_TYPE_GRAY: return 1;
    case PNG_COLOR_TYPE_GRAY_ALPHA: return 2;
    case PNG_COLOR_TYPE_RGB: return 3;
    case PNG_COLOR_TYPE_RGB_ALPHA: return 4;
    default: return 1;
  }
}

static void makeImage(Image* image, png_uint_32 width, png_uint_32 height, int bitDepth, int colorType, int interlace, int smooth)
{
  memset(image, 0, sizeof *image);
  image->width = width;
  image->height = height;
  image->bitDepth = bitDepth;
  image->colorType = colorType;
  image->interlace = interlace;
  image->rowBytes = ((size_t)width * (size_t)bitDepth * (size_t)channelsOf(colorType) + 7) / 8;
  image->pixels = (unsigned char*)malloc(image->rowBytes * height + 1);
  if (colorType == PNG_COLOR_TYPE_PALETTE)
  {
    image->paletteSize = bitDepth == 8 ? 200 : (1 << bitDepth) - (bitDepth > 1 ? 1 : 0);
    for (int i = 0; i < image->paletteSize; ++i)
    {
      image->palette[i].red = (png_byte)nextRandom();
      image->palette[i].green = (png_byte)nextRandom();
      image->palette[i].blue = (png_byte)nextRandom();
      image->paletteAlpha[i] = (png_byte)(i % 3 == 0 ? 255 : nextRandom());
    }
    image->alphaSize = image->paletteSize / 2;
    int perByte = 8 / bitDepth;
    for (png_uint_32 y = 0; y < height; ++y)
    {
      unsigned char* row = image->pixels + y * image->rowBytes;
      memset(row, 0, image->rowBytes);
      for (png_uint_32 x = 0; x < width; ++x)
      {
        unsigned index = smooth ? (x + y) % (unsigned)image->paletteSize : nextRandom() % (unsigned)image->paletteSize;
        if (bitDepth == 8)
          row[x] = (unsigned char)index;
        else
          row[x / perByte] |= (unsigned char)(index << (8 - bitDepth * (int)(x % perByte + 1)));
      }
    }
    return;
  }
  for (png_uint_32 y = 0; y < height; ++y)
    for (size_t i = 0; i < image->rowBytes; ++i)
      image->pixels[y * image->rowBytes + i] = (unsigned char)(smooth ? (y * 3 + i * 5) : nextRandom());
  /* the partial last byte of a row of 1, 2 or 4 bits: its unused bits zero, as libpng reads them back */
  size_t bits = (size_t)width * (size_t)bitDepth * (size_t)channelsOf(colorType);
  if (bits % 8)
    for (png_uint_32 y = 0; y < height; ++y)
      image->pixels[y * image->rowBytes + image->rowBytes - 1] &= (unsigned char)(0xFF << (8 - bits % 8));
  if ((colorType == PNG_COLOR_TYPE_GRAY || colorType == PNG_COLOR_TYPE_RGB) && (width + height) % 2 == 0)
  {
    int max = (1 << bitDepth) - 1;
    image->hasTransparent = 1;
    image->transparent.gray = (png_uint_16)(nextRandom() & (unsigned)max);
    image->transparent.red = (png_uint_16)(nextRandom() & (unsigned)max);
    image->transparent.green = (png_uint_16)(nextRandom() & (unsigned)max);
    image->transparent.blue = (png_uint_16)(nextRandom() & (unsigned)max);
  }
}

static void freeImage(Image* image)
{
  free(image->pixels);
  image->pixels = NULL;
}

static const char* colorTypeName(int colorType)
{
  switch (colorType)
  {
    case PNG_COLOR_TYPE_GRAY: return "gray";
    case PNG_COLOR_TYPE_GRAY_ALPHA: return "gray+alpha";
    case PNG_COLOR_TYPE_RGB: return "rgb";
    case PNG_COLOR_TYPE_RGB_ALPHA: return "rgba";
    case PNG_COLOR_TYPE_PALETTE: return "palette";
    default: return "?";
  }
}

static int rowsWritten = 0;
static void writeStatus(png_structp png, png_uint_32 row, int pass)
{
  (void)png;
  (void)row;
  (void)pass;
  rowsWritten++;
}

/* How an image is written: the writer's settings. */
typedef struct
{
  int filters;
  int level;
  int strategy;
  int windowBits;
  int memLevel;
  int flushRows;
  int chunks; /* write the ancillary chunks too */
  int userTransform;
  int benignWarnings; /* benign errors as warnings (png_set_benign_errors): a write's are errors otherwise */
} WriteSettings;

static void userWriteTransform(png_structp png, png_row_infop row, png_bytep data)
{
  (void)png;
  for (size_t i = 0; i < row->rowbytes; ++i)
    data[i] ^= 0x5A;
}

static void setChunks(png_structp png, png_infop info, const Image* image);

/* image written into out; 0 when libpng gave an error (printed) */
static int writeImage(const Image* image, const WriteSettings* settings, Memory* out)
{
  png_structp png = png_create_write_struct_2(PNG_LIBPNG_VER_STRING, NULL, harnessError, harnessWarning, &counts, countingMalloc, countingFree);
  if (!png)
    return 0;
  png_infop info = png_create_info_struct(png);
  png_bytep* volatile rows = NULL;
  if (setjmp(png_jmpbuf(png)))
  {
    png_destroy_write_struct(&png, &info);
    free(rows);
    return 0;
  }
  png_set_write_fn(png, out, memoryWrite, memoryFlush);
  png_set_write_status_fn(png, writeStatus);
  if (settings->benignWarnings)
    png_set_benign_errors(png, 1);
  png_set_IHDR(png, info, image->width, image->height, image->bitDepth, image->colorType, image->interlace, PNG_COMPRESSION_TYPE_BASE,
               PNG_FILTER_TYPE_BASE);
  if (image->colorType == PNG_COLOR_TYPE_PALETTE)
  {
    png_set_PLTE(png, info, image->palette, image->paletteSize);
    png_set_tRNS(png, info, image->paletteAlpha, image->alphaSize, NULL);
  }
  else if (image->hasTransparent)
    png_set_tRNS(png, info, NULL, 0, &image->transparent);
  png_set_filter(png, PNG_FILTER_TYPE_BASE, settings->filters);
  png_set_compression_level(png, settings->level);
  png_set_compression_strategy(png, settings->strategy);
  png_set_compression_window_bits(png, settings->windowBits);
  png_set_compression_mem_level(png, settings->memLevel);
  if (settings->flushRows)
    png_set_flush(png, settings->flushRows);
  if (settings->chunks)
    setChunks(png, info, image);
  if (settings->userTransform)
    png_set_write_user_transform_fn(png, userWriteTransform);
  png_write_info(png, info);
  rows = (png_bytep*)malloc(sizeof(png_bytep) * image->height);
  for (png_uint_32 y = 0; y < image->height; ++y)
    rows[y] = image->pixels + y * image->rowBytes;
  if (settings->userTransform)
  {
    /* (the user transform changes the row it is given: libpng hands it a copy) */
    png_write_image(png, rows);
  }
  else
    png_write_image(png, rows);
  png_write_end(png, info);
  png_destroy_write_struct(&png, &info);
  free(rows);
  return 1;
}

/* the ancillary chunks, every kind libpng writes */
static png_byte iccProfiles[4][132 + 12 + 36];
static void makeProfiles(void)
{
  /* a profile libpng takes for one (its header checks: the size, the signature, a known class and color space, a
     tag count that fits); an RGB display profile of no tags of interest: libpng warns of what it does not like */
  png_byte* iccProfile = iccProfiles[0];
  memset(iccProfile, 0, sizeof iccProfiles[0]);
  png_save_uint_32(iccProfile, (png_uint_32)sizeof iccProfiles[0]);
  memcpy(iccProfile + 4, "lcms", 4);
  png_save_uint_32(iccProfile + 8, 0x02100000u);
  memcpy(iccProfile + 12, "mntr", 4);
  memcpy(iccProfile + 16, "RGB ", 4);
  memcpy(iccProfile + 20, "XYZ ", 4);
  memcpy(iccProfile + 36, "acsp", 4);
  png_save_uint_32(iccProfile + 64, 0); /* perceptual */
  png_save_uint_32(iccProfile + 68, 0x0000F6D6u); /* the D50 illuminant */
  png_save_uint_32(iccProfile + 72, 0x00010000u);
  png_save_uint_32(iccProfile + 76, 0x0000D32Du);
  /* (a profile ID, an MD5 libpng does not check, of 16 bytes zlib does not shorten: iCCP's reader reads 81 bytes for the
     name, then wants 11 more, which the compressed profile of a name of one character has so) */
  for (int i = 0; i < 16; ++i)
    iccProfile[84 + i] = (png_byte)(i * 151 + 89);
  png_save_uint_32(iccProfile + 128, 1); /* one tag: a description */
  memcpy(iccProfile + 132, "desc", 4);
  png_save_uint_32(iccProfile + 136, 144);
  png_save_uint_32(iccProfile + 140, 36);
  memcpy(iccProfile + 144, "desc", 4);
  png_save_uint_32(iccProfile + 152, 20);
  memcpy(iccProfile + 156, "harness profile", 15);
  /* and three whose tag table libpng's reader refuses or warns of (png_icc_check_tag_table): a tag that ends past the
     profile; one that starts past it, whose id is no ICC signature (printed as a number); one at an offset not a multiple of
     4 (a warning, the profile kept) */
  for (int i = 1; i < 4; ++i)
    memcpy(iccProfiles[i], iccProfile, sizeof iccProfiles[0]);
  png_save_uint_32(iccProfiles[1] + 140, 100);
  png_save_uint_32(iccProfiles[2] + 132, 0x7E201F7Fu);
  png_save_uint_32(iccProfiles[2] + 136, 1000);
  png_save_uint_32(iccProfiles[3] + 136, 146);
  png_save_uint_32(iccProfiles[3] + 140, 20);
}

static void setChunks(png_structp png, png_infop info, const Image* image)
{
  png_set_gAMA_fixed(png, info, 45455);
  /* sRGB's primaries, or Adobe RGB's where the image has no sRGB, iCCP or cICP, which libpng's RGB to gray then takes its
     coefficients from (png_set_rgb_to_gray's defaults are sRGB's; mDCV's primaries come first, have_chromaticities) */
  int adobe = image->width % 3 == 2;
  png_fixed_point greenX = adobe ? 21000 : 30000, greenY = adobe ? 71000 : 60000;
  png_set_cHRM_fixed(png, info, 31270, 32900, 64000, 33000, greenX, greenY, 15000, 6000);
  if (image->width % 3 == 0)
    png_set_sRGB(png, info, (int)((image->width + image->height) % 4)); /* each rendering intent, 0 to 3 */
  else if (image->width % 3 == 1)
  {
    const png_byte* profile = iccProfiles[(image->width * image->height) % 4];
    /* (a name of one character, the shortest keyword, for half of them) */
    png_set_iCCP(png, info, (image->width + image->height) % 2 ? "harness" : "h", PNG_COMPRESSION_TYPE_BASE, profile, (png_uint_32)sizeof iccProfiles[0]);
  }
  png_color_8 bits;
  int depth = image->colorType == PNG_COLOR_TYPE_PALETTE ? 8 : image->bitDepth;
  /* every channel significant (as many bits as the depth, the most png_set_shift takes), or one bit fewer */
  bits.red = bits.green = bits.blue = bits.gray = bits.alpha = (png_byte)(depth == 1 || image->height % 2 ? depth : depth - 1);
  png_set_sBIT(png, info, &bits);
  png_color_16 background;
  memset(&background, 0, sizeof background);
  background.index = 0;
  background.gray = (png_uint_16)(((1 << image->bitDepth) - 1) / 3);
  background.red = background.gray;
  background.green = (png_uint_16)(background.gray / 2);
  background.blue = background.gray;
  png_set_bKGD(png, info, &background);
  if (image->colorType == PNG_COLOR_TYPE_PALETTE)
  {
    png_uint_16 histogram[256];
    for (int i = 0; i < image->paletteSize; ++i)
      histogram[i] = (png_uint_16)(i * 7 + 1);
    png_set_hIST(png, info, histogram);
  }
  png_set_pHYs(png, info, 2835, 3780, PNG_RESOLUTION_METER);
  png_set_oFFs(png, info, -12, 345, PNG_OFFSET_MICROMETER);
  char p0[] = "1.5", p1[] = "-2e3", p2[] = "0.25";
  char* params[3] = {p0, p1, p2};
  png_set_pCAL(png, info, "calibration", -100, 1000, PNG_EQUATION_BASE_E, 3, "kelvin", params);
  png_set_sCAL_s(png, info, PNG_SCALE_METER, "0.0254", "1.5e-2");
  png_time time;
  png_convert_from_time_t(&time, (time_t)1700000000 + (time_t)image->width * 86400);
  if (image->height % 3 == 2)
  {
    /* the last moment tIME has: a 31st day, and a leap second */
    time.month = 12;
    time.day = 31;
    time.hour = 23;
    time.minute = 59;
    time.second = 60;
  }
  png_set_tIME(png, info, &time);
  png_text text[7];
  memset(text, 0, sizeof text);
  char k0[] = "Title", k1[] = "Comment", k2[] = "Description", k3[] = "Author", k4[] = "Software";
  char t0[] = "harness image", t1[] = "a comment compressed with zlib, long enough to be worth it: aaaaaaaaaaaaaaaaaaaaaaaa";
  char t2[] = "iTXt text, uncompressed", t3[] = "iTXt text, compressed: bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
  char t4[] = "kpp";
  char l2[] = "en-gb", l3[] = "cs", tk2[] = "Popis", tk3[] = "Autor";
  text[0].compression = PNG_TEXT_COMPRESSION_NONE;
  text[0].key = k0;
  text[0].text = t0;
  text[1].compression = PNG_TEXT_COMPRESSION_zTXt;
  text[1].key = k1;
  text[1].text = t1;
  text[2].compression = PNG_ITXT_COMPRESSION_NONE;
  text[2].key = k2;
  text[2].text = t2;
  text[2].lang = l2;
  text[2].lang_key = tk2;
  text[3].compression = PNG_ITXT_COMPRESSION_zTXt;
  text[3].key = k3;
  text[3].text = t3;
  text[3].lang = l3;
  text[3].lang_key = tk3;
  text[4].compression = PNG_TEXT_COMPRESSION_NONE;
  text[4].key = k4;
  text[4].text = t4;
  /* and keywords the writer mends and warns of (png_check_keyword): spaces leading, doubled and trailing, beside 126 and 161,
     which a keyword may hold; 127 and 160, which it may not */
  char k5[] = " Spaced  ~key\xA1 ", k6[] = "Bad\x7Fkey\xA0";
  text[5].compression = PNG_TEXT_COMPRESSION_NONE;
  text[5].key = k5;
  text[5].text = t4;
  text[6].compression = PNG_TEXT_COMPRESSION_NONE;
  text[6].key = k6;
  text[6].text = t4;
  png_set_text(png, info, text, 7);
  png_sPLT_entry entries[4];
  for (int i = 0; i < 4; ++i)
  {
    entries[i].red = (png_uint_16)(i * 60);
    entries[i].green = (png_uint_16)(255 - i * 50);
    entries[i].blue = (png_uint_16)(i * i);
    entries[i].alpha = 255;
    entries[i].frequency = (png_uint_16)(100 - i);
  }
  png_sPLT_t palette;
  char paletteName[] = "harness palette";
  palette.name = paletteName;
  palette.depth = 8;
  palette.entries = entries;
  palette.nentries = 4;
  png_set_sPLT(png, info, &palette, 1);
  png_byte exif[] = {'M', 'M', 0, 42, 0, 0, 0, 8, 0, 0, 0, 0, 0, 0};
  png_set_eXIf_1(png, info, (png_uint_32)sizeof exif, exif);
  if (image->width % 3 != 2)
    png_set_cICP(png, info, 1, 13, 0, 1);
  png_set_cLLI_fixed(png, info, 10000000, 4000000);
  png_set_mDCV_fixed(png, info, 31270, 32900, 64000, 33000, greenX, greenY, 15000, 6000, 10000000, 50);
  png_unknown_chunk unknown[2];
  memset(unknown, 0, sizeof unknown);
  png_byte privateData[] = "private chunk data";
  memcpy(unknown[0].name, "prVt", 5);
  unknown[0].data = privateData;
  unknown[0].size = sizeof privateData;
  unknown[0].location = PNG_HAVE_IHDR;
  memcpy(unknown[1].name, "laTe", 5);
  unknown[1].data = privateData;
  unknown[1].size = 7;
  unknown[1].location = PNG_AFTER_IDAT;
  png_set_keep_unknown_chunks(png, PNG_HANDLE_CHUNK_ALWAYS, NULL, 0);
  png_set_unknown_chunks(png, info, unknown, 2);
}

/* the ancillary chunks as read */
static void printChunks(png_structp png, png_infop info)
{
  png_fixed_point gamma;
  if (png_get_gAMA_fixed(png, info, &gamma))
    printf("  gAMA %ld\n", (long)gamma);
  png_fixed_point wx, wy, rx, ry, gx, gy, bx, by;
  if (png_get_cHRM_fixed(png, info, &wx, &wy, &rx, &ry, &gx, &gy, &bx, &by))
    printf("  cHRM %ld %ld %ld %ld %ld %ld %ld %ld\n", (long)wx, (long)wy, (long)rx, (long)ry, (long)gx, (long)gy, (long)bx, (long)by);
  double dx, dy, dz, ex, ey, ez, fx, fy, fz;
  if (png_get_cHRM_XYZ(png, info, &dx, &dy, &dz, &ex, &ey, &ez, &fx, &fy, &fz))
    printf("  cHRM XYZ %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f\n", dx, dy, dz, ex, ey, ez, fx, fy, fz);
  int intent;
  if (png_get_sRGB(png, info, &intent))
    printf("  sRGB %d\n", intent);
  png_charp name;
  int compression;
  png_bytep profile;
  png_uint_32 profileLength;
  if (png_get_iCCP(png, info, &name, &compression, &profile, &profileLength))
    printf("  iCCP %s %d %lu %016llx\n", name, compression, (unsigned long)profileLength, hashBytes(HASH_START, profile, profileLength));
  png_color_8p bits;
  if (png_get_sBIT(png, info, &bits))
    printf("  sBIT %d %d %d %d %d\n", bits->red, bits->green, bits->blue, bits->gray, bits->alpha);
  png_color_16p background;
  if (png_get_bKGD(png, info, &background))
    printf("  bKGD %d %d %d %d %d\n", background->index, background->red, background->green, background->blue, background->gray);
  png_uint_16p histogram;
  if (png_get_hIST(png, info, &histogram))
    printf("  hIST %d %d %d\n", histogram[0], histogram[1], histogram[png_get_PLTE(png, info, NULL, NULL) ? 1 : 0]);
  png_bytep alpha;
  int alphaCount;
  png_color_16p transparent;
  if (png_get_tRNS(png, info, &alpha, &alphaCount, &transparent))
  {
    if (png_get_color_type(png, info) == PNG_COLOR_TYPE_PALETTE)
      printf("  tRNS %d entries %016llx\n", alphaCount, hashBytes(HASH_START, alpha, (size_t)alphaCount));
    else
      printf("  tRNS %d %d %d %d\n", transparent->gray, transparent->red, transparent->green, transparent->blue);
  }
  png_uint_32 resX, resY;
  int unit;
  if (png_get_pHYs(png, info, &resX, &resY, &unit))
    printf("  pHYs %lu %lu %d, %lu dpi x\n", (unsigned long)resX, (unsigned long)resY, unit, (unsigned long)png_get_x_pixels_per_inch(png, info));
  png_int_32 offX, offY;
  if (png_get_oFFs(png, info, &offX, &offY, &unit))
    printf("  oFFs %ld %ld %d, %.6f inch\n", (long)offX, (long)offY, unit, (double)png_get_x_offset_inches(png, info));
  png_charp purpose, units;
  png_int_32 x0, x1;
  int type, nparams;
  png_charpp params;
  if (png_get_pCAL(png, info, &purpose, &x0, &x1, &type, &nparams, &units, &params))
  {
    printf("  pCAL %s %ld %ld %d %s", purpose, (long)x0, (long)x1, type, units);
    for (int i = 0; i < nparams; ++i)
      printf(" %s", params[i]);
    printf("\n");
  }
  png_charp width, height;
  if (png_get_sCAL_s(png, info, &unit, &width, &height))
    printf("  sCAL %d %s %s\n", unit, width, height);
  double sw, sh;
  if (png_get_sCAL(png, info, &unit, &sw, &sh))
    printf("  sCAL as double %.6f %.6f\n", sw, sh);
  png_timep time;
  if (png_get_tIME(png, info, &time))
  {
    char rfc1123[29];
    if (png_convert_to_rfc1123_buffer(rfc1123, time))
      printf("  tIME %s\n", rfc1123);
  }
  png_textp text;
  int textCount = png_get_text(png, info, &text, NULL);
  for (int i = 0; i < textCount; ++i)
    printf("  text %d %s [%s|%s] (%lu, %lu) %s\n", text[i].compression, text[i].key, text[i].lang ? text[i].lang : "",
           text[i].lang_key ? text[i].lang_key : "", (unsigned long)text[i].text_length, (unsigned long)text[i].itxt_length, text[i].text);
  png_sPLT_tp palettes;
  int paletteCount = png_get_sPLT(png, info, &palettes);
  for (int i = 0; i < paletteCount; ++i)
  {
    printf("  sPLT %s depth %d, %d entries:", palettes[i].name, palettes[i].depth, palettes[i].nentries);
    for (int e = 0; e < palettes[i].nentries; ++e)
      printf(" %d,%d,%d,%d/%d", palettes[i].entries[e].red, palettes[i].entries[e].green, palettes[i].entries[e].blue,
             palettes[i].entries[e].alpha, palettes[i].entries[e].frequency);
    printf("\n");
  }
  png_uint_32 exifLength;
  png_bytep exif;
  if (png_get_eXIf_1(png, info, &exifLength, &exif))
    printf("  eXIf %lu %016llx\n", (unsigned long)exifLength, hashBytes(HASH_START, exif, exifLength));
  png_byte primaries, transfer, matrix, full;
  if (png_get_cICP(png, info, &primaries, &transfer, &matrix, &full))
    printf("  cICP %d %d %d %d\n", primaries, transfer, matrix, full);
  png_uint_32 maxCll, maxFall;
  if (png_get_cLLI_fixed(png, info, &maxCll, &maxFall))
    printf("  cLLI %lu %lu\n", (unsigned long)maxCll, (unsigned long)maxFall);
  png_fixed_point mwx, mwy, mrx, mry, mgx, mgy, mbx, mby;
  png_uint_32 maxLum, minLum;
  if (png_get_mDCV_fixed(png, info, &mwx, &mwy, &mrx, &mry, &mgx, &mgy, &mbx, &mby, &maxLum, &minLum))
    printf("  mDCV %ld %ld %ld %ld %ld %ld %ld %ld %lu %lu\n", (long)mwx, (long)mwy, (long)mrx, (long)mry, (long)mgx, (long)mgy,
           (long)mbx, (long)mby, (unsigned long)maxLum, (unsigned long)minLum);
  png_unknown_chunkp unknown;
  int unknownCount = png_get_unknown_chunks(png, info, &unknown);
  for (int i = 0; i < unknownCount; ++i)
    printf("  unknown %s %lu bytes at %d: %.*s\n", (const char*)unknown[i].name, (unsigned long)unknown[i].size, unknown[i].location,
           (int)unknown[i].size, (const char*)unknown[i].data);
  printf("  valid %08lx\n", (unsigned long)png_get_valid(png, info, 0xFFFFFFFFu));
}

/* a user chunk callback: prVt is taken, anything else left to libpng */
static int userChunks = 0;
static int readUserChunk(png_structp png, png_unknown_chunkp chunk)
{
  int* seen = (int*)png_get_user_chunk_ptr(png);
  (*seen)++;
  printf("  user chunk %s %lu bytes\n", (const char*)chunk->name, (unsigned long)chunk->size);
  if (memcmp(chunk->name, "laTe", 4) == 0)
  {
    /* a warning longer than libpng's messages (PNG_MAX_ERROR_TEXT): cut, after the chunk's name */
    char message[300];
    for (size_t i = 0; i < sizeof message - 1; ++i)
      message[i] = (char)('a' + i % 26);
    message[sizeof message - 1] = 0;
    png_chunk_warning(png, message);
  }
  return memcmp(chunk->name, "prVt", 4) == 0 ? 1 : 0;
}

/* image read back with no transform: its rows compared with what was written; the chunks printed */
static void readBack(const Image* image, const Memory* in, int chunks)
{
  png_structp png = png_create_read_struct_2(PNG_LIBPNG_VER_STRING, NULL, harnessError, harnessWarning, &counts, countingMalloc, countingFree);
  png_infop info = png_create_info_struct(png);
  png_infop end = png_create_info_struct(png);
  Memory source = *in;
  source.position = 0;
  if (setjmp(png_jmpbuf(png)))
  {
    png_destroy_read_struct(&png, &info, &end);
    return;
  }
  png_set_read_fn(png, &source, memoryRead);
  if (chunks)
  {
    png_set_keep_unknown_chunks(png, PNG_HANDLE_CHUNK_ALWAYS, NULL, 0);
    png_set_read_user_chunk_fn(png, &userChunks, readUserChunk);
  }
  png_read_png(png, info, PNG_TRANSFORM_IDENTITY, NULL);
  png_bytepp rows = png_get_rows(png, info);
  int same = png_get_image_width(png, info) == image->width && png_get_image_height(png, info) == image->height &&
             png_get_rowbytes(png, info) == image->rowBytes;
  /* the bits after a row's last pixel in its last byte are the row buffer's as libpng allocated it (png_combine_row
     writes the pixels' bits alone): left out */
  size_t bits = (size_t)png_get_image_width(png, info) * png_get_bit_depth(png, info) * png_get_channels(png, info);
  unsigned char last = bits % 8 ? (unsigned char)(0xFF << (8 - bits % 8)) : 0xFF;
  size_t rowBytes = png_get_rowbytes(png, info);
  unsigned char* row = (unsigned char*)malloc(rowBytes + 1);
  unsigned long long hash = HASH_START;
  for (png_uint_32 y = 0; y < png_get_image_height(png, info); ++y)
  {
    memcpy(row, rows[y], rowBytes);
    if (rowBytes)
      row[rowBytes - 1] &= last;
    hash = hashBytes(hash, row, rowBytes);
    if (same && memcmp(row, image->pixels + y * image->rowBytes, image->rowBytes) != 0)
      same = 0;
  }
  free(row);
  printf("  read back %s: %lux%lu depth %d %s channels %d interlace %d, rows %016llx\n", same ? "equal" : "DIFFERENT",
         (unsigned long)png_get_image_width(png, info), (unsigned long)png_get_image_height(png, info), png_get_bit_depth(png, info),
         colorTypeName(png_get_color_type(png, info)), png_get_channels(png, info), png_get_interlace_type(png, info), hash);
  if (chunks)
    printChunks(png, info);
  png_destroy_read_struct(&png, &info, &end);
}

/* The read transforms: each a set of calls before png_read_update_info. */
enum
{
  T_EXPAND = 1 << 0,
  T_STRIP_16 = 1 << 1,
  T_SCALE_16 = 1 << 2,
  T_GRAY_TO_RGB = 1 << 3,
  T_RGB_TO_GRAY = 1 << 4,
  T_BGR = 1 << 5,
  T_SWAP_ALPHA = 1 << 6,
  T_INVERT_ALPHA = 1 << 7,
  T_INVERT_MONO = 1 << 8,
  T_PACKING = 1 << 9,
  T_PACKSWAP = 1 << 10,
  T_SWAP = 1 << 11,
  T_FILLER = 1 << 12,
  T_SHIFT = 1 << 13,
  T_EXPAND_16 = 1 << 14,
  T_GAMMA = 1 << 15,
  T_BACKGROUND = 1 << 16,
  T_ALPHA_MODE = 1 << 17,
  T_QUANTIZE = 1 << 18,
  T_USER = 1 << 19,
  T_STRIP_ALPHA = 1 << 20,
  T_TRNS_TO_ALPHA = 1 << 21,
  T_ROWS = 1 << 22, /* row by row (png_read_row), not png_read_image */
  T_BACKGROUND_GREEN = 1 << 23, /* a background of a green unlike its red, blue and gray, which are alike */
  T_NO_END = 1 << 24, /* no png_read_end after the rows, as PngLoad reads */
};

/* PngLoad's read: RGBA8, png_read_image, no png_read_end */
#define T_PNGLOAD (T_EXPAND | T_GRAY_TO_RGB | T_STRIP_16 | T_FILLER | T_NO_END)

static const unsigned transformSets[] = {
  0,
  T_EXPAND,
  T_STRIP_16 | T_EXPAND,
  T_SCALE_16,
  T_GRAY_TO_RGB | T_EXPAND,
  T_RGB_TO_GRAY | T_EXPAND,
  T_BGR | T_SWAP_ALPHA,
  T_INVERT_ALPHA | T_INVERT_MONO,
  T_PACKING | T_PACKSWAP,
  T_SWAP | T_ROWS,
  T_FILLER | T_EXPAND | T_STRIP_16,
  T_SHIFT,
  T_EXPAND_16,
  T_GAMMA | T_EXPAND,
  T_BACKGROUND | T_EXPAND,
  T_ALPHA_MODE | T_EXPAND,
  T_QUANTIZE,
  T_USER | T_ROWS,
  T_STRIP_ALPHA | T_TRNS_TO_ALPHA,
  T_EXPAND | T_GRAY_TO_RGB | T_STRIP_16 | T_FILLER | T_ROWS, /* PngLoad's RGBA8 */
  T_GAMMA | T_BACKGROUND | T_STRIP_16 | T_EXPAND | T_ROWS,
  T_BACKGROUND | T_EXPAND_16,
  T_BACKGROUND_GREEN | T_GAMMA | T_EXPAND,
};

static void userReadTransform(png_structp png, png_row_infop row, png_bytep data)
{
  int* rowsSeen = (int*)png_get_user_transform_ptr(png);
  (*rowsSeen)++;
  for (size_t i = 0; i < row->rowbytes; ++i)
    data[i] = (png_byte)(data[i] * 3 + (png_byte)i);
}

static void applyTransforms(png_structp png, png_infop info, unsigned transforms, int* userRows)
{
  int colorType = png_get_color_type(png, info);
  int bitDepth = png_get_bit_depth(png, info);
  if (transforms & T_EXPAND)
    png_set_expand(png);
  if (transforms & T_TRNS_TO_ALPHA)
    png_set_tRNS_to_alpha(png);
  if (transforms & T_STRIP_16)
    png_set_strip_16(png);
  if (transforms & T_SCALE_16)
    png_set_scale_16(png);
  if (transforms & T_EXPAND_16)
    png_set_expand_16(png);
  if (transforms & T_STRIP_ALPHA)
    png_set_strip_alpha(png);
  if ((transforms & T_GRAY_TO_RGB) && (colorType == PNG_COLOR_TYPE_GRAY || colorType == PNG_COLOR_TYPE_GRAY_ALPHA))
    png_set_gray_to_rgb(png);
  if ((transforms & T_RGB_TO_GRAY) && (colorType & PNG_COLOR_MASK_COLOR))
    png_set_rgb_to_gray_fixed(png, 1, -1, -1);
  if (transforms & T_BGR)
    png_set_bgr(png);
  if (transforms & T_SWAP_ALPHA)
    png_set_swap_alpha(png);
  if (transforms & T_INVERT_ALPHA)
    png_set_invert_alpha(png);
  if (transforms & T_INVERT_MONO)
    png_set_invert_mono(png);
  if ((transforms & T_PACKING) && bitDepth < 8)
    png_set_packing(png);
  if ((transforms & T_PACKSWAP) && bitDepth < 8)
    png_set_packswap(png);
  if ((transforms & T_SWAP) && bitDepth == 16)
    png_set_swap(png);
  if (transforms & T_FILLER)
    png_set_add_alpha(png, 0xFFFF, PNG_FILLER_AFTER);
  if (transforms & T_SHIFT)
  {
    png_color_8p bits;
    if (png_get_sBIT(png, info, &bits))
      png_set_shift(png, bits);
  }
  if (transforms & T_GAMMA)
    png_set_gamma(png, 2.2, 0.45455);
  if (transforms & T_BACKGROUND)
  {
    png_color_16 background;
    memset(&background, 0, sizeof background);
    background.red = 200;
    background.green = 100;
    background.blue = 50;
    background.gray = 120;
    png_set_background(png, &background, PNG_BACKGROUND_GAMMA_SCREEN, 0, 1.0);
  }
  if (transforms & T_BACKGROUND_GREEN)
  {
    png_color_16 background;
    memset(&background, 0, sizeof background);
    background.red = 100;
    background.green = 200;
    background.blue = 100;
    background.gray = 100;
    png_set_background(png, &background, PNG_BACKGROUND_GAMMA_SCREEN, 0, 1.0);
  }
  if (transforms & T_ALPHA_MODE)
    png_set_alpha_mode(png, PNG_ALPHA_PREMULTIPLIED, PNG_DEFAULT_sRGB);
  if ((transforms & T_QUANTIZE) && colorType == PNG_COLOR_TYPE_RGB && bitDepth == 8)
  {
    png_color palette[16];
    for (int i = 0; i < 16; ++i)
    {
      palette[i].red = (png_byte)(i * 17);
      palette[i].green = (png_byte)(255 - i * 13);
      palette[i].blue = (png_byte)(i * 5);
    }
    png_set_quantize(png, palette, 16, 16, NULL, 1);
  }
  if (transforms & T_USER)
  {
    png_set_read_user_transform_fn(png, userReadTransform);
    png_set_user_transform_info(png, userRows, 0, 0);
  }
}

/* in read with transforms, its rows' hash printed */
static void readTransformed(const Memory* in, unsigned transforms)
{
  png_structp png = png_create_read_struct_2(PNG_LIBPNG_VER_STRING, NULL, harnessError, harnessWarning, &counts, countingMalloc, countingFree);
  png_infop info = png_create_info_struct(png);
  Memory source = *in;
  source.position = 0;
  unsigned char* volatile pixels = NULL;
  png_bytep* volatile rows = NULL;
  int userRows = 0;
  if (setjmp(png_jmpbuf(png)))
  {
    png_destroy_read_struct(&png, &info, NULL);
    free(pixels);
    free(rows);
    return;
  }
  png_set_read_fn(png, &source, memoryRead);
  png_read_info(png, info);
  applyTransforms(png, info, transforms, &userRows);
  int passes = png_set_interlace_handling(png);
  png_read_update_info(png, info);
  size_t rowBytes = png_get_rowbytes(png, info);
  png_uint_32 height = png_get_image_height(png, info);
  pixels = (unsigned char*)calloc(rowBytes * height + 1, 1);
  rows = (png_bytep*)malloc(sizeof(png_bytep) * height);
  for (png_uint_32 y = 0; y < height; ++y)
    rows[y] = pixels + y * rowBytes;
  if (transforms & T_ROWS)
  {
    for (int pass = 0; pass < passes; ++pass)
      for (png_uint_32 y = 0; y < height; ++y)
        png_read_row(png, rows[y], NULL);
  }
  else
    png_read_image(png, rows);
  if (!(transforms & T_NO_END))
    png_read_end(png, NULL);
  int grayStatus = (transforms & T_RGB_TO_GRAY) ? png_get_rgb_to_gray_status(png) : -1;
  printf("  transforms %06x: depth %d %s channels %d rowbytes %lu passes %d gray %d user rows %d, %016llx\n", transforms,
         png_get_bit_depth(png, info), colorTypeName(png_get_color_type(png, info)), png_get_channels(png, info), (unsigned long)rowBytes,
         passes, grayStatus, userRows, hashBytes(HASH_START, pixels, rowBytes * height));
  png_destroy_read_struct(&png, &info, NULL);
  free(pixels);
  free(rows);
}

/* the progressive reader */
typedef struct
{
  unsigned char* pixels;
  png_bytep* rows;
  size_t rowBytes;
  png_uint_32 height;
  int passes;
  int rowCalls;
  int nullRows;
  int ended;
  int infos;
  png_uint_32 stopAfter; /* rows: png_process_data_pause after this many (0: never) */
} Progressive;

static void progressiveInfo(png_structp png, png_infop info)
{
  Progressive* p = (Progressive*)png_get_progressive_ptr(png);
  p->infos++;
  p->passes = png_set_interlace_handling(png);
  png_set_expand(png);
  png_read_update_info(png, info);
  p->rowBytes = png_get_rowbytes(png, info);
  p->height = png_get_image_height(png, info);
  p->pixels = (unsigned char*)calloc(p->rowBytes * p->height + 1, 1);
  p->rows = (png_bytep*)malloc(sizeof(png_bytep) * p->height);
  for (png_uint_32 y = 0; y < p->height; ++y)
    p->rows[y] = p->pixels + y * p->rowBytes;
}

static void progressiveRow(png_structp png, png_bytep row, png_uint_32 rowNumber, int pass)
{
  Progressive* p = (Progressive*)png_get_progressive_ptr(png);
  (void)pass;
  p->rowCalls++;
  if (!row)
  {
    p->nullRows++;
    return;
  }
  png_progressive_combine_row(png, p->rows[rowNumber], row);
  if (p->stopAfter && (png_uint_32)p->rowCalls == p->stopAfter)
    png_process_data_pause(png, 1);
}

static void progressiveEnd(png_structp png, png_infop info)
{
  Progressive* p = (Progressive*)png_get_progressive_ptr(png);
  (void)info;
  p->ended++;
}

static void readProgressive(const Memory* in, size_t piece, png_uint_32 stopAfter)
{
  png_structp png = png_create_read_struct_2(PNG_LIBPNG_VER_STRING, NULL, harnessError, harnessWarning, &counts, countingMalloc, countingFree);
  png_infop info = png_create_info_struct(png);
  Progressive p;
  memset(&p, 0, sizeof p);
  p.stopAfter = stopAfter;
  volatile size_t at = 0;
  if (setjmp(png_jmpbuf(png)))
  {
    printf("  progressive by %lu: stopped at byte %lu\n", (unsigned long)piece, (unsigned long)at);
    png_destroy_read_struct(&png, &info, NULL);
    free(p.pixels);
    free(p.rows);
    return;
  }
  png_set_progressive_read_fn(png, &p, progressiveInfo, progressiveRow, progressiveEnd);
  size_t pauses = 0;
  while (at < in->size)
  {
    size_t length = piece < in->size - at ? piece : in->size - at;
    png_process_data(png, info, in->data + at, length);
    at += length;
    if (stopAfter && p.rowCalls >= (int)stopAfter && !pauses)
    {
      /* paused: what libpng did not take is given again */
      size_t left = png_process_data_pause(png, 0);
      pauses++;
      at -= left;
    }
  }
  printf("  progressive by %lu: infos %d, rows %d (%d null), passes %d, ended %d, pauses %lu, %016llx\n", (unsigned long)piece, p.infos,
         p.rowCalls, p.nullRows, p.passes, p.ended, (unsigned long)pauses,
         p.pixels ? hashBytes(HASH_START, p.pixels, p.rowBytes * p.height) : 0ull);
  png_destroy_read_struct(&png, &info, NULL);
  free(p.pixels);
  free(p.rows);
}

/* the simplified API */
static const png_uint_32 simpleFormats[] = {
  PNG_FORMAT_GRAY, PNG_FORMAT_GA, PNG_FORMAT_AG, PNG_FORMAT_RGB, PNG_FORMAT_BGR, PNG_FORMAT_RGBA, PNG_FORMAT_ARGB, PNG_FORMAT_BGRA,
  PNG_FORMAT_ABGR, PNG_FORMAT_LINEAR_Y, PNG_FORMAT_LINEAR_Y_ALPHA, PNG_FORMAT_LINEAR_RGB, PNG_FORMAT_LINEAR_RGB_ALPHA,
  PNG_FORMAT_RGB_COLORMAP, PNG_FORMAT_BGR_COLORMAP, PNG_FORMAT_RGBA_COLORMAP, PNG_FORMAT_ARGB_COLORMAP, PNG_FORMAT_BGRA_COLORMAP,
  PNG_FORMAT_ABGR_COLORMAP, PNG_FORMAT_LINEAR_RGB_ALPHA | PNG_FORMAT_FLAG_COLORMAP, PNG_FORMAT_LINEAR_Y | PNG_FORMAT_FLAG_COLORMAP,
};

static void readSimple(const Memory* in, int all)
{
  size_t formats = sizeof simpleFormats / sizeof simpleFormats[0];
  for (size_t f = 0; f < formats; f += all ? 1 : 4)
  {
    png_image image;
    memset(&image, 0, sizeof image);
    image.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_memory(&image, in->data, in->size))
    {
      printf("  simple begin failed: %s\n", image.message);
      png_image_free(&image);
      return;
    }
    if (f == 0)
      printf("  simple %lux%lu format %02lx flags %lx colormap %lu\n", (unsigned long)image.width, (unsigned long)image.height,
             (unsigned long)image.format, (unsigned long)image.flags, (unsigned long)image.colormap_entries);
    image.format = simpleFormats[f];
    size_t size = PNG_IMAGE_SIZE(image);
    unsigned char* buffer = (unsigned char*)malloc(size + 1);
    /* (with a NULL background an image with alpha is composited onto what the buffer holds, png.h: so it holds the same
       bytes in every build) */
    for (size_t i = 0; i < size + 1; ++i)
      buffer[i] = (unsigned char)(i * 7 + f);
    unsigned char* colormap = (unsigned char*)calloc(256 * 8, 1);
    png_color background = {30, 60, 90};
    png_int_32 stride = (f % 2) ? -(png_int_32)PNG_IMAGE_ROW_STRIDE(image) : 0;
    int ok = png_image_finish_read(&image, (f % 3) ? &background : NULL, buffer, stride, colormap);
    printf("  simple read %02lx: %d %u %s, colormap %lu, %016llx", (unsigned long)simpleFormats[f], ok, image.warning_or_error, image.message,
           (unsigned long)image.colormap_entries, ok ? hashBytes(HASH_START, buffer, size) : 0ull);
    if (ok && (image.format & PNG_FORMAT_FLAG_COLORMAP))
      printf(" %016llx", hashBytes(HASH_START, colormap, PNG_IMAGE_COLORMAP_SIZE(image)));
    printf("\n");
    if (ok)
    {
      /* and written back from the buffer */
      Memory out;
      memset(&out, 0, sizeof out);
      size_t written = 0;
      png_image back = image;
      back.opaque = NULL;
      back.warning_or_error = 0;
      if (png_image_write_to_memory(&back, NULL, &written, f % 2, buffer, stride, colormap))
      {
        out.data = (unsigned char*)malloc(written);
        out.size = written;
        if (png_image_write_to_memory(&back, out.data, &written, f % 2, buffer, stride, colormap))
          printf("  simple write %02lx: %lu bytes %016llx\n", (unsigned long)back.format, (unsigned long)written,
                 hashBytes(HASH_START, out.data, written));
        else
          printf("  simple write %02lx failed: %s\n", (unsigned long)back.format, back.message);
      }
      else
        printf("  simple write size %02lx failed: %s\n", (unsigned long)back.format, back.message);
      png_image_free(&back);
      memoryFree(&out);
    }
    else
      png_image_free(&image);
    free(buffer);
    free(colormap);
  }
}

/* writes, reads every way */
static void writeAndRead(void)
{
  static const int depths[5][5] = {
    {1, 2, 4, 8, 16}, /* gray */
    {8, 16, 0, 0, 0}, /* gray + alpha */
    {8, 16, 0, 0, 0}, /* rgb */
    {8, 16, 0, 0, 0}, /* rgb + alpha */
    {1, 2, 4, 8, 0},  /* palette */
  };
  static const int colorTypes[5] = {PNG_COLOR_TYPE_GRAY, PNG_COLOR_TYPE_GRAY_ALPHA, PNG_COLOR_TYPE_RGB, PNG_COLOR_TYPE_RGB_ALPHA,
                                    PNG_COLOR_TYPE_PALETTE};
  static const int filterSets[] = {PNG_ALL_FILTERS, PNG_FILTER_NONE, PNG_FILTER_SUB, PNG_FILTER_UP, PNG_FILTER_AVG, PNG_FILTER_PAETH,
                                   PNG_FILTER_SUB | PNG_FILTER_PAETH};
  /* (5 wide: Adam7's second pass has one column of it, which the progressive reader must not skip) */
  static const png_uint_32 sizes[][2] = {{1, 1}, {5, 9}, {7, 5}, {33, 17}, {64, 3}, {3, 64}, {130, 41}};
  int round = 0;
  for (int c = 0; c < 5; ++c)
    for (int d = 0; d < 5 && depths[c][d]; ++d)
      for (int interlace = 0; interlace < 2; ++interlace)
        for (size_t s = 0; s < sizeof sizes / sizeof sizes[0]; ++s, ++round)
        {
          if ((round % 3) && s == sizeof sizes / sizeof sizes[0] - 1)
            continue; /* the large one a third of the time */
          Image image;
          makeImage(&image, sizes[s][0], sizes[s][1], depths[c][d], colorTypes[c], interlace ? PNG_INTERLACE_ADAM7 : PNG_INTERLACE_NONE,
                    round % 4 == 1);
          WriteSettings settings;
          settings.filters = filterSets[round % (int)(sizeof filterSets / sizeof filterSets[0])];
          settings.level = round % 10;
          settings.strategy = round % 5;
          settings.windowBits = 8 + round % 8;
          settings.memLevel = 1 + round % 9;
          settings.flushRows = round % 7 == 3 ? 2 : 0;
          settings.chunks = round % 4 == 0;
          settings.userTransform = 0;
          settings.benignWarnings = 0;
          Memory png;
          memset(&png, 0, sizeof png);
          rowsWritten = 0;
          printf("%s %d bits %lux%lu %s, filters %02x level %d strategy %d window %d memory %d flush %d chunks %d\n", colorTypeName(colorTypes[c]),
                 depths[c][d], (unsigned long)image.width, (unsigned long)image.height, interlace ? "interlaced" : "progressive", settings.filters,
                 settings.level, settings.strategy, settings.windowBits, settings.memLevel, settings.flushRows, settings.chunks);
          if (writeImage(&image, &settings, &png))
          {
            printf("  written %lu bytes, %d rows, %d flushes, %016llx\n", (unsigned long)png.size, rowsWritten, png.flushes,
                   hashBytes(HASH_START, png.data, png.size));
            readBack(&image, &png, settings.chunks);
            for (size_t t = 0; t < sizeof transformSets / sizeof transformSets[0]; ++t)
              if ((round + (int)t) % 3 == 0 || s < 2)
                readTransformed(&png, transformSets[t]);
            static const size_t pieces[] = {1, 7, 64, 1000, 1u << 30};
            readProgressive(&png, pieces[round % 5], 0);
            if (round % 6 == 0)
              readProgressive(&png, 100, image.height / 2 + 1);
            readSimple(&png, round % 5 == 0);
          }
          printCounts("after the image");
          memoryFree(&png);
          freeImage(&image);
        }
}

/* the user transform on write, and the MNG features: intrapixel differencing, an empty PLTE allowed */
static void writeSpecial(void)
{
  printf("special writes\n");
  Image image;
  makeImage(&image, 19, 11, 8, PNG_COLOR_TYPE_RGB_ALPHA, PNG_INTERLACE_NONE, 0);
  WriteSettings settings = {PNG_ALL_FILTERS, 6, 0, 15, 8, 0, 0, 1, 0};
  Memory png;
  memset(&png, 0, sizeof png);
  if (writeImage(&image, &settings, &png))
  {
    printf("  user transform: %lu bytes %016llx\n", (unsigned long)png.size, hashBytes(HASH_START, png.data, png.size));
    readTransformed(&png, 0);
  }
  memoryFree(&png);
  /* MNG's intrapixel differencing: written with filter method 64 into an MNG datastream's PNG */
  png_structp write = png_create_write_struct_2(PNG_LIBPNG_VER_STRING, NULL, harnessError, harnessWarning, &counts, countingMalloc, countingFree);
  png_infop info = png_create_info_struct(write);
  if (!setjmp(png_jmpbuf(write)))
  {
    png_set_write_fn(write, &png, memoryWrite, memoryFlush);
    png_permit_mng_features(write, PNG_ALL_MNG_FEATURES);
    png_set_sig_bytes(write, 8); /* no signature: an MNG holds it */
    png_set_IHDR(write, info, image.width, image.height, 8, PNG_COLOR_TYPE_RGB_ALPHA, PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_BASE,
                 PNG_INTRAPIXEL_DIFFERENCING);
    png_write_info(write, info);
    for (png_uint_32 y = 0; y < image.height; ++y)
      png_write_row(write, image.pixels + y * image.rowBytes);
    png_write_end(write, NULL);
    printf("  intrapixel differencing: %lu bytes %016llx\n", (unsigned long)png.size, hashBytes(HASH_START, png.data, png.size));
  }
  png_destroy_write_struct(&write, &info);
  /* read back as MNG's PNG: the signature skipped as written */
  png_structp read = png_create_read_struct_2(PNG_LIBPNG_VER_STRING, NULL, harnessError, harnessWarning, &counts, countingMalloc, countingFree);
  png_infop readInfo = png_create_info_struct(read);
  if (!setjmp(png_jmpbuf(read)))
  {
    Memory source = png;
    source.position = 0;
    png_set_read_fn(read, &source, memoryRead);
    png_permit_mng_features(read, PNG_ALL_MNG_FEATURES);
    png_set_sig_bytes(read, 8);
    png_read_png(read, readInfo, PNG_TRANSFORM_IDENTITY, NULL);
    png_bytepp rows = png_get_rows(read, readInfo);
    int same = 1;
    for (png_uint_32 y = 0; y < image.height; ++y)
      same = same && memcmp(rows[y], image.pixels + y * image.rowBytes, image.rowBytes) == 0;
    printf("  intrapixel read back %s, filter type %d\n", same ? "equal" : "DIFFERENT", png_get_filter_type(read, readInfo));
  }
  png_destroy_read_struct(&read, &readInfo, NULL);
  memoryFree(&png);
  freeImage(&image);
  printCounts("after the special writes");
}

/* the write transforms, through png_write_png: each kind of image written with each, interlaced and not, then read back
   as it is (the transforms change the rows libpng copies, not the application's) */
static void writeTransformed(void)
{
  static const int kinds[][2] = {{1, PNG_COLOR_TYPE_GRAY},       {16, PNG_COLOR_TYPE_GRAY},     {8, PNG_COLOR_TYPE_GRAY_ALPHA},
                                 {16, PNG_COLOR_TYPE_GRAY_ALPHA}, {8, PNG_COLOR_TYPE_RGB},       {16, PNG_COLOR_TYPE_RGB},
                                 {8, PNG_COLOR_TYPE_RGB_ALPHA},  {16, PNG_COLOR_TYPE_RGB_ALPHA}, {4, PNG_COLOR_TYPE_PALETTE}};
  static const int transforms[] = {PNG_TRANSFORM_BGR,
                                   PNG_TRANSFORM_INVERT_MONO,
                                   PNG_TRANSFORM_SWAP_ENDIAN,
                                   PNG_TRANSFORM_SWAP_ALPHA,
                                   PNG_TRANSFORM_INVERT_ALPHA,
                                   PNG_TRANSFORM_PACKSWAP,
                                   PNG_TRANSFORM_SHIFT,
                                   PNG_TRANSFORM_BGR | PNG_TRANSFORM_SWAP_ALPHA | PNG_TRANSFORM_INVERT_ALPHA | PNG_TRANSFORM_SWAP_ENDIAN};
  printf("write transforms\n");
  for (size_t k = 0; k < sizeof kinds / sizeof kinds[0]; ++k)
    for (size_t t = 0; t < sizeof transforms / sizeof transforms[0]; ++t)
    {
      Image image;
      makeImage(&image, 13, 7, kinds[k][0], kinds[k][1], (k + t) % 2 ? PNG_INTERLACE_ADAM7 : PNG_INTERLACE_NONE, 0);
      Memory png;
      memset(&png, 0, sizeof png);
      png_bytep* volatile rows = (png_bytep*)malloc(sizeof(png_bytep) * image.height);
      for (png_uint_32 y = 0; y < image.height; ++y)
        rows[y] = image.pixels + y * image.rowBytes;
      png_structp write = png_create_write_struct_2(PNG_LIBPNG_VER_STRING, NULL, harnessError, harnessWarning, &counts, countingMalloc,
                                                    countingFree);
      png_infop info = png_create_info_struct(write);
      int written = 0;
      if (!setjmp(png_jmpbuf(write)))
      {
        png_set_write_fn(write, &png, memoryWrite, memoryFlush);
        png_set_IHDR(write, info, image.width, image.height, image.bitDepth, image.colorType, image.interlace, PNG_COMPRESSION_TYPE_BASE,
                     PNG_FILTER_TYPE_BASE);
        if (image.colorType == PNG_COLOR_TYPE_PALETTE)
          png_set_PLTE(write, info, image.palette, image.paletteSize);
        if (transforms[t] & PNG_TRANSFORM_SHIFT)
        {
          /* (the significant bits png_set_shift shifts to: fewer than the depth where it has more than 4) */
          png_byte bits = (png_byte)(image.colorType == PNG_COLOR_TYPE_PALETTE ? 5
                                     : image.bitDepth > 8                     ? 12
                                     : image.bitDepth > 4                     ? 5
                                                                              : image.bitDepth);
          png_color_8 significant = {bits, bits, bits, bits, bits};
          png_set_sBIT(write, info, &significant);
        }
        png_set_rows(write, info, rows);
        png_write_png(write, info, transforms[t], NULL);
        written = 1;
      }
      png_destroy_write_struct(&write, &info);
      free(rows);
      printf("  %s %d bits %s, transforms %04x: ", colorTypeName(image.colorType), image.bitDepth,
             image.interlace ? "interlaced" : "progressive", transforms[t]);
      if (written)
      {
        printf("%lu bytes %016llx\n", (unsigned long)png.size, hashBytes(HASH_START, png.data, png.size));
        readTransformed(&png, 0);
      }
      else
        printf("not written\n");
      memoryFree(&png);
      freeImage(&image);
    }
  printCounts("after the write transforms");
}

/* errors: a PNG broken each way, read; each error printed by harnessError */
static void readBroken(const char* what, const unsigned char* data, size_t size, int crcAction, int limits)
{
  printf("broken: %s\n", what);
  png_structp png = png_create_read_struct_2(PNG_LIBPNG_VER_STRING, NULL, harnessError, harnessWarning, &counts, countingMalloc, countingFree);
  png_infop info = png_create_info_struct(png);
  Memory source;
  memset(&source, 0, sizeof source);
  source.data = (unsigned char*)data;
  source.size = size;
  if (setjmp(png_jmpbuf(png)))
  {
    png_destroy_read_struct(&png, &info, NULL);
    printCounts("after the error");
    return;
  }
  png_set_read_fn(png, &source, memoryRead);
  if (crcAction)
    png_set_crc_action(png, crcAction, crcAction);
  if (limits)
  {
    png_set_user_limits(png, 16, 16);
    png_set_chunk_cache_max(png, 3);
    png_set_chunk_malloc_max(png, 200);
  }
  png_set_benign_errors(png, crcAction == PNG_CRC_QUIET_USE);
  png_read_png(png, info, PNG_TRANSFORM_EXPAND | PNG_TRANSFORM_STRIP_16, NULL);
  png_bytepp rows = png_get_rows(png, info);
  unsigned long long hash = HASH_START;
  for (png_uint_32 y = 0; y < png_get_image_height(png, info); ++y)
    hash = hashBytes(hash, rows[y], png_get_rowbytes(png, info));
  printf("  read %lux%lu, %016llx\n", (unsigned long)png_get_image_width(png, info), (unsigned long)png_get_image_height(png, info), hash);
  png_destroy_read_struct(&png, &info, NULL);
  printCounts("after the read");
}

/* a PNG read as it is after the application checked the first sigBytes bytes of its signature (png_set_sig_bytes),
   with MNG's features permitted or not: they are not for a PNG datastream, which a signature libpng read from its first 3
   bytes says the stream is (PNG_HAVE_PNG_SIGNATURE: a warning) */
static void readAfterSignature(const Memory* in, int sigBytes, int mng)
{
  printf("signature checked to byte %d%s\n", sigBytes, mng ? ", MNG features permitted" : "");
  png_structp png = png_create_read_struct_2(PNG_LIBPNG_VER_STRING, NULL, harnessError, harnessWarning, &counts, countingMalloc, countingFree);
  png_infop info = png_create_info_struct(png);
  if (!setjmp(png_jmpbuf(png)))
  {
    Memory source = *in;
    source.position = (size_t)sigBytes;
    png_set_read_fn(png, &source, memoryRead);
    png_set_sig_bytes(png, sigBytes);
    if (mng)
      png_permit_mng_features(png, PNG_ALL_MNG_FEATURES);
    png_read_png(png, info, PNG_TRANSFORM_IDENTITY, NULL);
    png_bytepp rows = png_get_rows(png, info);
    unsigned long long hash = HASH_START;
    for (png_uint_32 y = 0; y < png_get_image_height(png, info); ++y)
      hash = hashBytes(hash, rows[y], png_get_rowbytes(png, info));
    printf("  read %lux%lu, %016llx\n", (unsigned long)png_get_image_width(png, info), (unsigned long)png_get_image_height(png, info), hash);
  }
  png_destroy_read_struct(&png, &info, NULL);
}

/* the offset of the chunk named name in a PNG, or 0 */
static size_t chunkAt(const Memory* m, const char* name)
{
  size_t at = 8;
  while (at + 12 <= m->size)
  {
    png_uint_32 length = png_get_uint_32(m->data + at);
    if (memcmp(m->data + at + 4, name, 4) == 0)
      return at;
    at += 12 + length;
  }
  return 0;
}

/* the CRC of a PNG chunk (zlib's crc32), for a chunk the harness changes */
static unsigned long crc32ForHarness(const unsigned char* data, size_t length)
{
  unsigned long crc = 0xFFFFFFFFul;
  for (size_t i = 0; i < length; ++i)
  {
    crc ^= data[i];
    for (int k = 0; k < 8; ++k)
      crc = (crc >> 1) ^ (0xEDB88320ul & (0ul - (crc & 1)));
  }
  return crc ^ 0xFFFFFFFFul;
}

static void errors(void)
{
  Image image;
  makeImage(&image, 40, 30, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE, 0);
  WriteSettings settings = {PNG_ALL_FILTERS, 6, 0, 15, 8, 0, 1, 0, 0};
  Memory good;
  memset(&good, 0, sizeof good);
  writeImage(&image, &settings, &good);
  unsigned char* bad = (unsigned char*)malloc(good.size);
  readBroken("none", good.data, good.size, 0, 0);
  memcpy(bad, good.data, good.size);
  bad[1] = 'Q';
  readBroken("signature", bad, good.size, 0, 0);
  readBroken("truncated in the header", good.data, 20, 0, 0);
  readBroken("truncated in the data", good.data, good.size / 2, 0, 0);
  memcpy(bad, good.data, good.size);
  bad[8 + 8 + 8] = 7; /* IHDR's bit depth */
  readBroken("bit depth (and so a CRC error)", bad, good.size, 0, 0);
  readBroken("bit depth, CRC errors ignored", bad, good.size, PNG_CRC_QUIET_USE, 0);
  memcpy(bad, good.data, good.size);
  size_t text = chunkAt(&good, "tEXt");
  if (text)
    bad[text + 9] ^= 0x20;
  readBroken("tEXt's CRC", bad, good.size, 0, 0);
  readBroken("tEXt's CRC, warned", bad, good.size, PNG_CRC_WARN_USE, 0);
  readBroken("tEXt's CRC, discarded", bad, good.size, PNG_CRC_WARN_DISCARD, 0);
  memcpy(bad, good.data, good.size);
  size_t idat = chunkAt(&good, "IDAT");
  if (idat)
  {
    bad[idat + 8 + 40] ^= 0x55;
    /* the chunk's CRC made right again: the zlib stream is what is broken */
    png_uint_32 length = png_get_uint_32(bad + idat);
    png_save_uint_32(bad + idat + 8 + length, (png_uint_32)crc32ForHarness(bad + idat + 4, length + 4));
  }
  readBroken("zlib data", bad, good.size, 0, 0);
  readBroken("user limits", good.data, good.size, 0, 1);
  memcpy(bad, good.data, good.size);
  bad[8 + 8 + 9] = 1; /* IHDR's color type: 1, which no PNG has; its CRC made right */
  png_save_uint_32(bad + 8 + 8 + 13, (png_uint_32)crc32ForHarness(bad + 8 + 4, 4 + 13));
  readBroken("color type 1", bad, good.size, 0, 0);
  free(bad);
  /* an empty PLTE after IHDR in an RGB image: png_set_PLTE refuses a palette of no entries, once png_crc_read has read
     its 0 bytes */
  unsigned char* empty = (unsigned char*)malloc(good.size + 12);
  memcpy(empty, good.data, 8 + 25);
  png_save_uint_32(empty + 8 + 25, 0);
  memcpy(empty + 8 + 25 + 4, "PLTE", 4);
  png_save_uint_32(empty + 8 + 25 + 8, (png_uint_32)crc32ForHarness((const unsigned char*)"PLTE", 4));
  memcpy(empty + 8 + 25 + 12, good.data + 8 + 25, good.size - 8 - 25);
  readBroken("an empty PLTE", empty, good.size + 12, 0, 0);
  free(empty);
  /* an interlaced image whose last IDAT's CRC is wrong, read as PngLoad reads, with no png_read_end: the last row of the
     last pass ends the IDAT data, and its CRC is checked there */
  printf("broken: the last IDAT's CRC of an interlaced image, read as PngLoad reads\n");
  Image laced;
  makeImage(&laced, 40, 30, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_ADAM7, 0);
  Memory lacedPng;
  memset(&lacedPng, 0, sizeof lacedPng);
  writeImage(&laced, &settings, &lacedPng);
  size_t lastIdat = 0;
  for (size_t at = 8; at + 12 <= lacedPng.size; at += 12 + png_get_uint_32(lacedPng.data + at))
    if (memcmp(lacedPng.data + at + 4, "IDAT", 4) == 0)
      lastIdat = at;
  if (lastIdat)
  {
    lacedPng.data[lastIdat + 8 + png_get_uint_32(lacedPng.data + lastIdat)] ^= 0x01;
    readTransformed(&lacedPng, T_PNGLOAD);
  }
  else
    printf("  no IDAT\n");
  memoryFree(&lacedPng);
  freeImage(&laced);
  printCounts("after the broken interlaced image");
  readAfterSignature(&good, 2, 1);
  readAfterSignature(&good, 3, 1);
  /* a 1-bit gray image's tRNS of gray level 2, one past its last (png_set_tRNS warns), and then its bKGD
     (png_handle_bKGD refuses it) */
  Image gray;
  makeImage(&gray, 6, 4, 1, PNG_COLOR_TYPE_GRAY, PNG_INTERLACE_NONE, 0);
  Memory grayPng;
  memset(&grayPng, 0, sizeof grayPng);
  writeImage(&gray, &settings, &grayPng);
  size_t trns = chunkAt(&grayPng, "tRNS");
  if (trns)
  {
    png_save_uint_16(grayPng.data + trns + 8, 2);
    png_save_uint_32(grayPng.data + trns + 8 + 2, (png_uint_32)crc32ForHarness(grayPng.data + trns + 4, 2 + 4));
    readBroken("tRNS gray level out of range", grayPng.data, grayPng.size, 0, 0);
  }
  else
    printf("no tRNS in the gray image\n");
  size_t bkgd = chunkAt(&grayPng, "bKGD");
  if (bkgd)
  {
    png_save_uint_16(grayPng.data + bkgd + 8, 2);
    png_save_uint_32(grayPng.data + bkgd + 8 + 2, (png_uint_32)crc32ForHarness(grayPng.data + bkgd + 4, 2 + 4));
    readBroken("bKGD gray level out of range too", grayPng.data, grayPng.size, 0, 0);
  }
  else
    printf("no bKGD in the gray image\n");
  memoryFree(&grayPng);
  freeImage(&gray);
  /* a palette index one past the palette (index 200 of 200 entries): the writer refuses it, and written with benign
     errors as warnings, so does the reader */
  printf("palette index past the palette\n");
  Image indexed;
  makeImage(&indexed, 6, 4, 8, PNG_COLOR_TYPE_PALETTE, PNG_INTERLACE_NONE, 0);
  indexed.pixels[0] = (unsigned char)indexed.paletteSize;
  WriteSettings plain = {PNG_ALL_FILTERS, 6, 0, 15, 8, 0, 0, 0, 0};
  Memory indexedPng;
  memset(&indexedPng, 0, sizeof indexedPng);
  printf("  written: %d\n", writeImage(&indexed, &plain, &indexedPng));
  memoryFree(&indexedPng);
  plain.benignWarnings = 1;
  printf("  written with benign errors as warnings: %d\n", writeImage(&indexed, &plain, &indexedPng));
  readAfterSignature(&indexedPng, 0, 0); /* (as it is: the reader checks the indexes of a palette not expanded) */
  memoryFree(&indexedPng);
  freeImage(&indexed);
  /* a palette of 4 entries for a 1-bit image, set before the IHDR (png_set_PLTE then takes up to 256): png_write_PLTE
     refuses it */
  printf("palette of 4 entries for 1 bit\n");
  static Memory plteOut;
  png_structp plte = png_create_write_struct_2(PNG_LIBPNG_VER_STRING, NULL, harnessError, harnessWarning, &counts, countingMalloc, countingFree);
  png_infop plteInfo = png_create_info_struct(plte);
  if (!setjmp(png_jmpbuf(plte)))
  {
    png_set_write_fn(plte, &plteOut, memoryWrite, memoryFlush);
    png_color colors[4] = {{0, 0, 0}, {255, 0, 0}, {0, 255, 0}, {0, 0, 255}};
    png_set_PLTE(plte, plteInfo, colors, 4);
    png_set_IHDR(plte, plteInfo, 8, 2, 1, PNG_COLOR_TYPE_PALETTE, PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_BASE, PNG_FILTER_TYPE_BASE);
    png_write_info(plte, plteInfo);
    printf("  written: %lu bytes\n", (unsigned long)plteOut.size);
  }
  png_destroy_write_struct(&plte, &plteInfo);
  memoryFree(&plteOut);
  /* png_set_pCAL of 256 parameters, one more than pCAL holds */
  printf("pCAL of 256 parameters\n");
  png_structp pcal = png_create_write_struct_2(PNG_LIBPNG_VER_STRING, NULL, harnessError, harnessWarning, &counts, countingMalloc, countingFree);
  png_infop pcalInfo = png_create_info_struct(pcal);
  if (!setjmp(png_jmpbuf(pcal)))
  {
    static char one[] = "1";
    static char* many[256];
    for (int i = 0; i < 256; ++i)
      many[i] = one;
    png_set_IHDR(pcal, pcalInfo, 4, 4, 8, PNG_COLOR_TYPE_GRAY, PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_BASE, PNG_FILTER_TYPE_BASE);
    png_set_pCAL(pcal, pcalInfo, "calibration", 0, 1, PNG_EQUATION_LINEAR, 256, "unit", many);
    png_charp purpose, units;
    png_int_32 x0, x1;
    int type, nparams = 0;
    png_charpp params;
    png_uint_32 valid = png_get_pCAL(pcal, pcalInfo, &purpose, &x0, &x1, &type, &nparams, &units, &params);
    printf("  set: %u, %d parameters\n", (unsigned)valid, valid ? nparams : 0);
  }
  png_destroy_write_struct(&pcal, &pcalInfo);
  /* the simplified API's message */
  png_image simple;
  memset(&simple, 0, sizeof simple);
  simple.version = PNG_IMAGE_VERSION;
  unsigned char junk[64];
  for (size_t i = 0; i < sizeof junk; ++i)
    junk[i] = (unsigned char)nextRandom();
  int ok = png_image_begin_read_from_memory(&simple, junk, sizeof junk);
  printf("simple junk: %d %u %s\n", ok, simple.warning_or_error, simple.message);
  png_image_free(&simple);
  memset(&simple, 0, sizeof simple);
  simple.version = PNG_IMAGE_VERSION;
  ok = png_image_begin_read_from_memory(&simple, good.data, good.size / 2);
  if (ok)
  {
    simple.format = PNG_FORMAT_RGBA;
    unsigned char* buffer = (unsigned char*)malloc(PNG_IMAGE_SIZE(simple));
    ok = png_image_finish_read(&simple, NULL, buffer, 0, NULL);
    free(buffer);
  }
  printf("simple truncated: %d %u %s\n", ok, simple.warning_or_error, simple.message);
  png_image_free(&simple);
  memoryFree(&good);
  freeImage(&image);
  /* a write error: an invalid IHDR */
  printf("broken write\n");
  png_structp write = png_create_write_struct_2(PNG_LIBPNG_VER_STRING, NULL, harnessError, harnessWarning, &counts, countingMalloc, countingFree);
  png_infop info = png_create_info_struct(write);
  if (!setjmp(png_jmpbuf(write)))
  {
    Memory out;
    memset(&out, 0, sizeof out);
    png_set_write_fn(write, &out, memoryWrite, memoryFlush);
    png_set_IHDR(write, info, 0, 10, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_BASE, PNG_FILTER_TYPE_BASE);
    png_write_info(write, info);
    printf("  written: %lu bytes\n", (unsigned long)out.size);
    memoryFree(&out);
  }
  png_destroy_write_struct(&write, &info);
  printCounts("after the broken write");
}

static void helpers(void)
{
  printf("libpng %s, %lu, header %s\n", png_get_libpng_ver(NULL), (unsigned long)png_access_version_number(), png_get_header_ver(NULL));
  printf("copyright %016llx\n", hashBytes(HASH_START, png_get_copyright(NULL), strlen(png_get_copyright(NULL))));
  png_byte buffer[4];
  png_save_uint_32(buffer, 0xDEADBEEFu);
  printf("uint32 %02x%02x%02x%02x %lu\n", buffer[0], buffer[1], buffer[2], buffer[3], (unsigned long)png_get_uint_32(buffer));
  png_save_int_32(buffer, -123456789);
  printf("int32 %ld\n", (long)png_get_int_32(buffer));
  png_save_uint_16(buffer, 0xBEEF);
  printf("uint16 %u\n", (unsigned)png_get_uint_16(buffer));
  static const png_byte signature[8] = {137, 80, 78, 71, 13, 10, 26, 10};
  /* (the sign of each: png_sig_cmp returns memcmp's result, whose size C leaves to the implementation: glibc's memcmp
     gives -66 for the GIF, and so does a C build, while kpp's release build, which inlines png_sig_cmp into this
     function across files, has LLVM compare the 8 bytes it then knows of in place and give -1, as clang's -flto would) */
  int sigs[3] = {png_sig_cmp(signature, 0, 8), png_sig_cmp(signature, 2, 4), png_sig_cmp((png_const_bytep) "GIF89a..", 0, 8)};
  printf("signature %d %d %d\n", (sigs[0] > 0) - (sigs[0] < 0), (sigs[1] > 0) - (sigs[1] < 0), (sigs[2] > 0) - (sigs[2] < 0));
  /* cHRM's end points as XYZ (png_get_cHRM_XYZ_fixed): of sRGB's primaries with D65's white, and with a white beyond
     the line from red to green, whose blue scale is below 0 (png_XYZ_from_xy gives none) */
  static const png_fixed_point whites[2][2] = {{31270, 32900}, {50000, 50000}};
  png_structp chrm = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, harnessError, harnessWarning);
  png_infop chrmInfo = png_create_info_struct(chrm);
  if (!setjmp(png_jmpbuf(chrm)))
    for (int w = 0; w < 2; ++w)
    {
      png_set_cHRM_fixed(chrm, chrmInfo, whites[w][0], whites[w][1], 64000, 33000, 30000, 60000, 15000, 6000);
      png_fixed_point e[9];
      png_uint_32 valid = png_get_cHRM_XYZ_fixed(chrm, chrmInfo, &e[0], &e[1], &e[2], &e[3], &e[4], &e[5], &e[6], &e[7], &e[8]);
      printf("cHRM XYZ of white %ld %ld:", (long)whites[w][0], (long)whites[w][1]);
      if (valid)
        for (int k = 0; k < 9; ++k)
          printf(" %ld", (long)e[k]);
      else
        printf(" none");
      printf("\n");
    }
  png_destroy_write_struct(&chrm, &chrmInfo);
  png_time time;
  png_convert_from_time_t(&time, (time_t)951782400); /* 2000-02-29 */
  char rfc1123[29];
  printf("time %d-%d-%d %d:%d:%d %s\n", time.year, time.month, time.day, time.hour, time.minute, time.second,
         png_convert_to_rfc1123_buffer(rfc1123, &time) ? rfc1123 : "?");
}

/* a PNG file read as PngLoad reads it (RGBA8), and through the simplified API */
static void readFile(const char* path)
{
  FILE* file = fopen(path, "rb");
  if (!file)
  {
    printf("%s: not found\n", path);
    return;
  }
  Memory m;
  memset(&m, 0, sizeof m);
  unsigned char chunk[65536];
  size_t got;
  while ((got = fread(chunk, 1, sizeof chunk, file)) > 0)
    memoryAppend(&m, chunk, got);
  fclose(file);
  printf("%s: %lu bytes\n", path, (unsigned long)m.size);
  quiet = 1;
  readTransformed(&m, T_PNGLOAD);
  readSimple(&m, 0);
  quiet = 0;
  memoryFree(&m);
  printCounts("after the file");
}

int main(int argc, char** argv)
{
  makeProfiles();
  helpers();
  writeAndRead();
  writeSpecial();
  writeTransformed();
  errors();
  if (argc > 1)
  {
    FILE* list = fopen(argv[1], "r");
    if (!list)
    {
      printf("no list %s\n", argv[1]);
      return 1;
    }
    char line[4096];
    while (fgets(line, sizeof line, list))
    {
      size_t length = strlen(line);
      while (length && (line[length - 1] == '\n' || line[length - 1] == '\r'))
        line[--length] = 0;
      if (length)
        readFile(line);
    }
    fclose(list);
  }
  printf("done\n");
  return 0;
}
