/* SDL3's differential harness (docs/path-to-factorio.md, "Converting the C libraries"): built once with the C library
   and once converted with it, it must print the same bytes. It runs SDL headless, as a test does with no screen,
   sound card or gamepad: the dummy video and audio drivers, the software renderer and virtual joysticks, beside SDL's
   own code that needs none of them:
   - its strings and standard library: SDL_snprintf and SDL_sscanf of each conversion, the integer and float parsers
     and printers, the string, UTF-8 and wide string functions, iconv, the character classes, qsort and bsearch, the
     random numbers, the checksums, the math functions and environments;
   - hints with their priorities and callbacks, properties of each type, I/O streams of each kind (memory, dynamic
     memory and one of the program's own, as the game streams its files) and their endian readers and writers;
   - rectangles: intersections, unions, enclosing points and lines clipped, of ints and of floats;
   - pixel formats and surfaces: every format's masks and names, colors mapped both ways, surfaces converted between
     the formats, filled, blitted in each blend mode with color and alpha mods, color keys and RLE, scaled, tiled,
     stretched, flipped, rotated, premultiplied, written to BMP and PNG and read back, and YUV converted both ways;
   - audio: samples converted between formats, channels and rates, audio streams with gains, ratios and channel maps,
     SDL_MixAudio, WAV files of each encoding loaded from memory, and the dummy driver's devices and streams;
   - events: each type's description, the queue with its filters, watches, registered types and limit; the keyboard's
     names, keycodes of each modifier and the keymap; virtual joysticks as joysticks and as gamepads of a mapping
     (their axes, buttons, hats, balls, touchpads, sensors, rumble and LED, and mappings added and read back);
   - video on the dummy driver: displays and their modes, windows, their sizes, positions and flags, the events they
     send, popups and modal windows, the window surface, keyboard, text and mouse input as a video driver sends it
     (SDL_events_c.h), the cursors and the clipboard, and the software renderer drawing into a window and into a
     surface (points, lines, rectangles, geometry, textures of each blend and scale mode, rotated and flipped, nine-grid
     and tiled, debug text, viewports, clips, scales, logical presentations and targets), each read back;
   - threads, mutexes, conditions, semaphores, read-write and spin locks, thread-local storage and atomics, of which it
     prints only what no interleaving changes; the log's priorities, prefixes and output function; dates and times;
     and files and storage below the current directory (drv-files), written, read, copied, renamed, listed and removed.
   Each prints what it gets back, hashed where it is large. It includes SDL_internal.h first, as SDL's own files do, so
   that the converter converts it with them, SDL's public headers read in their context (its surfaces are the program's
   own memory or SDL's, whose width, height, pitch and pixels it reads from SDL_surface_c.h's struct, which begins
   with the public one's fields that SDL_internal.h hides). It keeps away from four bugs of SDL 3.4.18, each noted where
   it would be reached, that read past the memory they are given or through a null pointer, or free memory twice, and
   makes one call that changes SDL's state in a statement, as C leaves the order of a call's arguments open.

     SDL3 > output.txt (harness.cmd SDL3 builds and compares both; DRV_ONLY=testName runs one test) */
#include "SDL_internal.h"
#include "video/SDL_surface_c.h"
#include "events/SDL_events_c.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned long long drvState = 0x9E3779B97F4A7C15ull;

static unsigned long long drvNext(void)
{
  drvState ^= drvState << 13;
  drvState ^= drvState >> 7;
  drvState ^= drvState << 17;
  return drvState;
}

static unsigned int drvBelow(unsigned int n) { return (unsigned int)(drvNext() % n); }

static int drvBetween(int low, int high) { return low + (int)drvBelow((unsigned int)(high - low + 1)); }

#define DRV_FNV 0xCBF29CE484222325ull

static unsigned long long drvHash(unsigned long long hash, const void* bytes, size_t length)
{
  const unsigned char* b = (const unsigned char*)bytes;
  size_t i;
  for (i = 0; i < length; i++)
  {
    hash ^= b[i];
    hash *= 0x100000001B3ull;
  }
  return hash;
}

static unsigned long long drvHashValue(unsigned long long hash, long long value)
{
  unsigned char bytes[8];
  int i;
  for (i = 0; i < 8; i++)
    bytes[i] = (unsigned char)((unsigned long long)value >> (8 * i));
  return drvHash(hash, bytes, 8);
}

static unsigned long long drvHashText(unsigned long long hash, const char* text)
{
  if (text == NULL)
    return drvHashValue(hash, -1);
  return drvHash(hash, text, strlen(text) + 1);
}

/* A float's bits, which print the same from any printf. */
static unsigned int drvFloatBits(float value)
{
  unsigned int bits;
  memcpy(&bits, &value, 4);
  return bits;
}

static unsigned long long drvDoubleBits(double value)
{
  unsigned long long bits;
  memcpy(&bits, &value, 8);
  return bits;
}

static void drvSection(const char* name) { printf("== %s\n", name); }

static const char* drvError(void)
{
  const char* error = SDL_GetError();
  return error && *error ? error : "(none)";
}

static void drvFail(const char* what)
{
  printf("setup failed: %s: %s\n", what, drvError());
  exit(1);
}

static const char* drvText(const char* text) { return text ? text : "(null)"; }

static void drvRandomBytes(void* bytes, size_t length)
{
  unsigned char* b = (unsigned char*)bytes;
  size_t i;
  for (i = 0; i < length; i++)
    b[i] = (unsigned char)drvNext();
}

/* ---- strings ---- */

static void drvFormatted(const char* format, ...)
{
  char buffer[200];
  va_list ap;
  int n;
  va_start(ap, format);
  n = SDL_vsnprintf(buffer, sizeof(buffer), format, ap);
  va_end(ap);
  printf("snprintf \"%s\" -> %d [%s]\n", format, n, buffer);
}

static void testFormat(void)
{
  char small[8];
  char* allocated = NULL;
  int n;
  drvSection("SDL_snprintf");
  drvFormatted("%d %i %d %d", 0, -1, 2147483647, (int)(-2147483647 - 1));
  drvFormatted("%u %x %X %o", 4294967295u, 0xdeadbeefu, 0xdeadbeefu, 0777u);
  drvFormatted("%5d|%-5d|%05d|%+d|% d", 42, 42, 42, 42, 42);
  drvFormatted("%.3d|%8.3d|%-8.3d|%.0d", 7, 7, 7, 0);
  drvFormatted("%#x|%#o|%#X|%#.4x", 255u, 8u, 255u, 1u);
  drvFormatted("%ld %lu %lx", -123456789L, 123456789UL, 0xabcdefUL);
  drvFormatted("%lld %llu %llx", -9223372036854775807LL - 1, 18446744073709551615ULL, 0x123456789abcdefULL);
  drvFormatted("%hd %hu %hhd %hhu", (short)-12345, (unsigned short)54321, (signed char)-12, (unsigned char)250);
  drvFormatted("%zu %zd", (size_t)123456, (size_t)654321);
  drvFormatted("%c%c%c|%3c|%-3c|", 'a', 'b', 'c', 'x', 'y');
  drvFormatted("%s|%10s|%-10s|%.2s|%10.3s|", "text", "right", "left", "precision", "both");
  drvFormatted("%s", (const char*)NULL);
  drvFormatted("%ls|%5ls|%-5ls|", L"wide", L"ab", L"cd");
  drvFormatted("%f %f %f %f", 0.0, 1.5, -2.25, 1234567.890625);
  drvFormatted("%.0f %.1f %.10f %10.4f %-10.2f|", 2.5, 0.05, 3.14159265358979, -1.0 / 3, 1e6);
  drvFormatted("%e %E %.3e %12.4e", 12345.678, 0.000123, 1e100, -5e-300);
  drvFormatted("%g %g %g %g %G", 100000.0, 1000000.0, 0.0001, 0.00001, 1e-20);
  drvFormatted("%+f % f %08.3f %-+8.2f|", 1.0, 1.0, -3.5, 2.0);
  {
    /* (a NaN of each sign from its bits: one that arithmetic makes is either, as the compiler folds it) */
    unsigned long long quiet = 0x7FF8000000000000ull, negative = 0xFFF8000000000000ull;
    double nan1, nan2;
    memcpy(&nan1, &quiet, 8);
    memcpy(&nan2, &negative, 8);
    drvFormatted("%f %f %f %f %e %g", 1e308 * 10, -1e308 * 10, nan1, nan2, nan1, 1e308 * 10);
  }
  drvFormatted("%%|%5%|%d%%", 50);
  drvFormatted("%*d|%-*d|%.*f", 6, 1, 6, 2, 3, 2.0);
  n = SDL_snprintf(small, sizeof(small), "%s-%d", "truncated", 123456);
  printf("snprintf truncated -> %d [%s]\n", n, small);
  n = SDL_snprintf(NULL, 0, "%d%s", 99, "length only");
  printf("snprintf NULL -> %d\n", n);
  n = SDL_asprintf(&allocated, "%s %d %.2f", "asprintf", 7, 7.25);
  printf("asprintf -> %d [%s]\n", n, drvText(allocated));
  SDL_free(allocated);
  {
    wchar_t wide[32];
    n = SDL_swprintf(wide, 32, L"%d-%ls", 12, L"wide");
    printf("swprintf -> %d len %d first %d last %d\n", n, (int)SDL_wcslen(wide), (int)wide[0], (int)wide[n > 0 ? n - 1 : 0]);
  }
}

static void testScan(void)
{
  int a = 0, b = 0, c = 0, n = 0;
  unsigned int u = 0;
  long l = 0;
  long long ll = 0;
  short h = 0;
  float f = 0;
  double d = 0;
  char text[32];
  char rest[32];
  char ch = 0;
  int r;
  drvSection("SDL_sscanf");
  r = SDL_sscanf("12 -34 +56", "%d %d %d", &a, &b, &c);
  printf("sscanf ints -> %d: %d %d %d\n", r, a, b, c);
  r = SDL_sscanf("ff 0x1A 017", "%x %i %i", &u, &a, &b);
  printf("sscanf hex -> %d: %u %d %d\n", r, u, a, b);
  r = SDL_sscanf("777 -2147483648 9223372036854775807", "%o %ld %lld", &u, &l, &ll);
  printf("sscanf long -> %d: %u %ld %lld\n", r, u, l, ll);
  r = SDL_sscanf("-1234 word,rest", "%hd %31[a-z],%31s", &h, text, rest);
  printf("sscanf set -> %d: %d [%s] [%s]\n", r, h, text, rest);
  r = SDL_sscanf("3.25 -1e-3", "%f %lf", &f, &d);
  printf("sscanf floats -> %d: %08x %016llx\n", r, drvFloatBits(f), drvDoubleBits(d));
  r = SDL_sscanf("abc 42", "%c%*s %d%n", &ch, &a, &n);
  printf("sscanf skip -> %d: %c %d %d\n", r, ch, a, n);
  r = SDL_sscanf("width123456", "width%3d%2d", &a, &b);
  printf("sscanf widths -> %d: %d %d\n", r, a, b);
  r = SDL_sscanf("no numbers", "%d", &a);
  printf("sscanf none -> %d\n", r);
  r = SDL_sscanf("", "%d", &a);
  printf("sscanf empty -> %d\n", r);
}

static void testNumbers(void)
{
  static const char* const texts[] = {"0", "123", "-123", "+77", "  42xyz", "0x1f", "0X7FFFFFFF", "077", "0b101",
                                      "zz", "-0x80000000", "9223372036854775807", "9223372036854775808",
                                      "-9223372036854775809", "18446744073709551615", "18446744073709551616", "",
                                      "   ", "-", "1e5", "z1"};
  static const int bases[] = {0, 2, 8, 10, 16, 36};
  static const char* const floats[] = {"0", "1.5", "-2.25e3", "  .5", "1e-310", "1e400", "-1e400", "0x1.8p3",
                                       "inf", "-INFINITY", "nan", "12abc", "1.7976931348623157e308", "4.9e-324",
                                       "", "e5", "+.e1", "3.14159265358979323846264338327950288"};
  char buffer[80];
  unsigned long long hash = DRV_FNV;
  size_t i, k;
  drvSection("integer and float parsing");
  for (i = 0; i < sizeof(texts) / sizeof(texts[0]); i++)
    for (k = 0; k < sizeof(bases) / sizeof(bases[0]); k++)
    {
      char* end = NULL;
      long l = SDL_strtol(texts[i], &end, bases[k]);
      long lEnd = (long)(end - texts[i]);
      unsigned long ul = SDL_strtoul(texts[i], &end, bases[k]);
      long ulEnd = (long)(end - texts[i]);
      long long ll = SDL_strtoll(texts[i], &end, bases[k]);
      long llEnd = (long)(end - texts[i]);
      unsigned long long ull = SDL_strtoull(texts[i], &end, bases[k]);
      long ullEnd = (long)(end - texts[i]);
      printf("strto \"%s\" base %d: %ld@%ld %lu@%ld %lld@%ld %llu@%ld\n", texts[i], bases[k], l, lEnd, ul, ulEnd, ll,
             llEnd, ull, ullEnd);
    }
  for (i = 0; i < sizeof(floats) / sizeof(floats[0]); i++)
  {
    char* end = NULL;
    double value = SDL_strtod(floats[i], &end);
    printf("strtod \"%s\": %016llx@%ld atof %016llx atoi %d\n", floats[i], drvDoubleBits(value), (long)(end - floats[i]),
           drvDoubleBits(SDL_atof(floats[i])), SDL_atoi(floats[i]));
  }
  for (k = 2; k <= 36; k += (k < 16 ? 1 : 10))
  {
    printf("itoa radix %d: %s", (int)k, SDL_itoa(-123456789, buffer, (int)k));
    printf(" %s", SDL_uitoa(4294967295u, buffer, (int)k));
    printf(" %s", SDL_ltoa(-2147483647L - 1, buffer, (int)k));
    printf(" %s", SDL_ultoa(123456789UL, buffer, (int)k));
    printf(" %s", SDL_lltoa(-9223372036854775807LL - 1, buffer, (int)k));
    printf(" %s\n", SDL_ulltoa(18446744073709551615ULL, buffer, (int)k));
  }
  for (i = 0; i < 2000; i++)
  {
    long long next = (long long)drvNext();
    long long value = next >> drvBelow(63);
    int radix = drvBetween(2, 36);
    char* end = NULL;
    SDL_lltoa(value, buffer, radix);
    hash = drvHashText(hash, buffer);
    hash = drvHashValue(hash, SDL_strtoll(buffer, &end, radix));
    hash = drvHashValue(hash, end - buffer);
  }
  printf("itoa and strtoll round trips: %016llx\n", hash);
}

static void testStrings(void)
{
  static const char* const pairs[][2] = {
    {"abc", "abc"}, {"abc", "abd"}, {"ABC", "abc"}, {"abc", "ab"}, {"", "a"}, {"Hello World", "hello world"},
    {"stra\xC3\x9F" "e", "STRASSE"}, {"\xC3\x89t\xC3\xA9", "\xC3\xA9T\xC3\x89"}, {"\xCE\xA3\xCE\xB1", "\xCF\x83\xCE\x91"},
    {"\xD0\x9F\xD1\x80\xD0\xB8", "\xD0\xBF\xD0\xA0\xD0\x98"}, {"a\xC3\xA9z", "A\xC3\x89Y"}, {"\xFF\xFE", "\xFF\xFF"},
    {"\xC3", "\xC3\xA9"}, {"z", "\xC3\xA0"}};
  char buffer[64];
  char* saved;
  char* token;
  const char* text;
  size_t i, length, r;
  unsigned long long hash = DRV_FNV;
  drvSection("strings");
  for (i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++)
  {
    int cmp = SDL_strcmp(pairs[i][0], pairs[i][1]);
    int ncmp = SDL_strncmp(pairs[i][0], pairs[i][1], 2);
    int casecmp = SDL_strcasecmp(pairs[i][0], pairs[i][1]);
    int ncasecmp = SDL_strncasecmp(pairs[i][0], pairs[i][1], 3);
    printf("cmp %d: %d %d %d %d\n", (int)i, cmp < 0 ? -1 : cmp > 0, ncmp < 0 ? -1 : ncmp > 0, casecmp < 0 ? -1 : casecmp > 0,
           ncasecmp < 0 ? -1 : ncasecmp > 0);
  }
  r = SDL_strlcpy(buffer, "a fairly long string that is cut", 10);
  printf("strlcpy -> %d [%s]\n", (int)r, buffer);
  r = SDL_strlcat(buffer, "+appended", 16);
  printf("strlcat -> %d [%s]\n", (int)r, buffer);
  r = SDL_utf8strlcpy(buffer, "ab\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80", 7);
  printf("utf8strlcpy -> %d [%s] %d\n", (int)r, buffer, (int)strlen(buffer));
  r = SDL_utf8strlcpy(buffer, "ab\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80", 11);
  printf("utf8strlcpy -> %d %d\n", (int)r, (int)strlen(buffer));
  {
    /* (each kind of lead byte at its edges, and bytes that lead nothing, before three trailing bytes: utf8strlcpy cuts
       before a character it cannot copy whole) */
    static const unsigned char leads[] = {0x7F, 0x80, 0xBF, 0xC0, 0xC2, 0xDF, 0xE0, 0xEF, 0xF0, 0xF4, 0xF5, 0xFF};
    char text[6], copy[8];
    size_t l, n;
    for (l = 0; l < sizeof(leads); l++)
    {
      text[0] = 'a';
      text[1] = (char)leads[l];
      text[2] = (char)0x80;
      text[3] = (char)0xBF;
      text[4] = (char)0x80;
      text[5] = 0;
      printf("utf8strlcpy %02x:", leads[l]);
      for (n = 1; n <= 7; n++)
        printf(" %d", (int)SDL_utf8strlcpy(copy, text, n));
      printf("\n");
    }
  }
  printf("utf8strlen %d %d strnlen %d %d\n", (int)SDL_utf8strlen("ab\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80"),
         (int)SDL_utf8strnlen("ab\xC3\xA9\xE2\x82\xAC", 4), (int)SDL_strlen("12345"), (int)SDL_strnlen("12345", 3));
  strcpy(buffer, "Mixed Case 123 \xC3\xA9");
  printf("strupr [%s]", SDL_strupr(buffer));
  printf(" strlwr [%s]", SDL_strlwr(buffer));
  printf(" strrev [%s]\n", SDL_strrev(buffer));
  text = "the quick brown fox jumps over the lazy dog";
  printf("strchr %d strrchr %d strstr %d strnstr %d %d strcasestr %d strpbrk %d\n", (int)(SDL_strchr(text, 'q') - text),
         (int)(SDL_strrchr(text, 'o') - text), (int)(SDL_strstr(text, "the") - text), SDL_strnstr(text, "fox", 18) != NULL,
         SDL_strnstr(text, "fox", 19) != NULL, (int)(SDL_strcasestr(text, "LAZY") - text),
         (int)(SDL_strpbrk(text, "xyz") - text));
  printf("not found: %d %d %d\n", SDL_strchr(text, '!') == NULL, SDL_strstr(text, "cat") == NULL,
         SDL_strchr(text, 0) == text + strlen(text));
  {
    char* copy = SDL_strdup(text);
    char* part = SDL_strndup(text, 9);
    printf("strdup [%s] strndup [%s]\n", copy, part);
    SDL_free(copy);
    SDL_free(part);
  }
  strcpy(buffer, ",a,,bb;ccc;;,dddd,");
  for (token = SDL_strtok_r(buffer, ",;", &saved); token; token = SDL_strtok_r(NULL, ",;", &saved))
    printf("token [%s]\n", token);
  /* UTF-8 steps over valid, overlong, surrogate, truncated and out of range sequences. */
  {
    static const char utf8[] = "A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\xC0\x80\xED\xA0\x80\xF4\x90\x80\x80\xE2\x82\xFF"
                               "\x80\xFE\xC3";
    const char* p = utf8;
    size_t left = sizeof(utf8) - 1;
    printf("steps:");
    while (left > 0)
    {
      Uint32 codepoint = SDL_StepUTF8(&p, &left);
      printf(" %x@%d", (unsigned int)codepoint, (int)(p - utf8));
    }
    printf("\nback:");
    p = utf8 + sizeof(utf8) - 1;
    while (p > utf8)
    {
      Uint32 codepoint = SDL_StepBackUTF8(utf8, &p);
      printf(" %x@%d", (unsigned int)codepoint, (int)(p - utf8));
    }
    printf("\n");
  }
  for (i = 0; i < 0x110000; i += (i < 0x800 ? 1 : 97))
  {
    char out[8] = {0};
    char* end = SDL_UCS4ToUTF8((Uint32)i, out);
    const char* p = out;
    size_t left = (size_t)(end - out);
    hash = drvHash(hash, out, left);
    hash = drvHashValue(hash, SDL_StepUTF8(&p, &left));
  }
  printf("UCS4ToUTF8 round trips: %016llx\n", hash);
  hash = DRV_FNV;
  for (i = 0; i < 256; i++)
  {
    int x = (int)i;
    int classes = (SDL_isalpha(x) != 0) | (SDL_isalnum(x) != 0) << 1 | (SDL_isblank(x) != 0) << 2 | (SDL_iscntrl(x) != 0) << 3 |
                  (SDL_isdigit(x) != 0) << 4 | (SDL_isxdigit(x) != 0) << 5 | (SDL_ispunct(x) != 0) << 6 |
                  (SDL_isspace(x) != 0) << 7 | (SDL_isupper(x) != 0) << 8 | (SDL_islower(x) != 0) << 9 |
                  (SDL_isprint(x) != 0) << 10 | (SDL_isgraph(x) != 0) << 11;
    hash = drvHashValue(hash, classes);
    hash = drvHashValue(hash, SDL_toupper(x));
    hash = drvHashValue(hash, SDL_tolower(x));
  }
  printf("character classes: %016llx\n", hash);
  {
    wchar_t wide[32];
    wchar_t* dup;
    wchar_t* end = NULL;
    const wchar_t* number = L"  -0x1F rest";
    length = SDL_wcslcpy(wide, L"Wide Text", 6);
    printf("wcslcpy -> %d len %d", (int)length, (int)SDL_wcslen(wide));
    length = SDL_wcslcat(wide, L" More", 32);
    printf(" wcslcat -> %d nlen %d", (int)length, (int)SDL_wcsnlen(wide, 4));
    dup = SDL_wcsdup(wide);
    printf(" wcsstr %d wcsnstr %d cmp %d ncmp %d casecmp %d ncasecmp %d", (int)(SDL_wcsstr(dup, L"More") - dup),
           SDL_wcsnstr(dup, L"More", 5) != NULL, SDL_wcscmp(dup, L"Wide") > 0, SDL_wcsncmp(dup, L"Widx", 3),
           SDL_wcscasecmp(L"ABC", L"abc"), SDL_wcsncasecmp(L"ABx", L"aby", 2));
    printf(" wcstol %ld", SDL_wcstol(number, &end, 16));
    printf("@%d\n", (int)(end - number));
    SDL_free(dup);
  }
}

/* ---- the standard library ---- */

static int SDLCALL drvCompareInts(const void* a, const void* b)
{
  int x = *(const int*)a, y = *(const int*)b;
  return x < y ? -1 : x > y;
}

static int SDLCALL drvCompareKeyed(void* userdata, const void* a, const void* b)
{
  /* by the bits userdata masks, then by the value, descending */
  unsigned int mask = *(const unsigned int*)userdata;
  unsigned int x = *(const unsigned int*)a, y = *(const unsigned int*)b;
  if ((x & mask) != (y & mask))
    return (x & mask) < (y & mask) ? -1 : 1;
  return x > y ? -1 : x < y;
}

static int SDLCALL drvCompareNames(const void* a, const void* b)
{
  return SDL_strcmp(*(char* const*)a, *(char* const*)b);
}

static void testStdlib(void)
{
  static int values[3000];
  static unsigned int keyed[777];
  unsigned char data[4099];
  unsigned long long hash = DRV_FNV;
  Uint64 random = 12345;
  unsigned int mask = 0xF0;
  int i, found = 0, missed = 0;
  drvSection("standard library");
  for (i = 0; i < 3000; i++)
    values[i] = (int)(drvNext() % 2001) - 1000;
  SDL_qsort(values, 3000, sizeof(int), drvCompareInts);
  for (i = 1; i < 3000; i++)
    if (values[i - 1] > values[i])
      printf("qsort out of order at %d\n", i);
  printf("qsort: %016llx first %d last %d\n", drvHash(DRV_FNV, values, sizeof(values)), values[0], values[2999]);
  for (i = -1100; i <= 1100; i += 7)
  {
    const int* at = (const int*)SDL_bsearch(&i, values, 3000, sizeof(int), drvCompareInts);
    if (at)
      found += *at == i;
    else
      missed++;
  }
  printf("bsearch: %d found %d missed\n", found, missed);
  for (i = 0; i < 777; i++)
    keyed[i] = (unsigned int)drvNext() & 0xFFFF;
  SDL_qsort_r(keyed, 777, sizeof(unsigned int), drvCompareKeyed, &mask);
  printf("qsort_r: %016llx", drvHash(DRV_FNV, keyed, sizeof(keyed)));
  printf(" bsearch_r %d %d\n", SDL_bsearch_r(&keyed[100], keyed, 777, sizeof(unsigned int), drvCompareKeyed, &mask) != NULL,
         SDL_bsearch_r(&keyed[500], keyed, 777, sizeof(unsigned int), drvCompareKeyed, &mask) != NULL);
  for (i = 0; i < 1000; i++)
  {
    hash = drvHashValue(hash, SDL_rand_r(&random, 1000));
    hash = drvHashValue(hash, drvFloatBits(SDL_randf_r(&random)));
    hash = drvHashValue(hash, SDL_rand_bits_r(&random));
    hash = drvHashValue(hash, SDL_rand_r(&random, -5));
  }
  printf("rand_r: %016llx state %016llx\n", hash, (unsigned long long)random);
  SDL_srand(424242);
  printf("rand: %d", (int)SDL_rand(100));
  printf(" %d", (int)SDL_rand(1000000));
  printf(" %08x", drvFloatBits(SDL_randf()));
  printf(" %08x\n", (unsigned int)SDL_rand_bits());
  drvRandomBytes(data, sizeof(data));
  for (i = 0; i <= 4099; i += (i < 16 ? 1 : 333))
    printf("checksums %d: crc16 %04x crc32 %08x murmur3 %08x %08x\n", i, (unsigned int)SDL_crc16(0, data, (size_t)i),
           (unsigned int)SDL_crc32(0, data, (size_t)i), (unsigned int)SDL_murmur3_32(data, (size_t)i, 0),
           (unsigned int)SDL_murmur3_32(data + 1, (size_t)(i > 0 ? i - 1 : 0), 0x9747b28c));
  printf("crc chained: %04x %08x\n", (unsigned int)SDL_crc16(SDL_crc16(0, data, 100), data + 100, 200),
         (unsigned int)SDL_crc32(SDL_crc32(0, data, 100), data + 100, 200));
  {
    Uint32 words[9];
    SDL_memset4(words, 0xA1B2C3D4u, 9);
    memmove(data + 1, data, 64);
    SDL_memmove(data + 3, data + 9, 40);
    SDL_memcpy(data + 200, data + 300, 50);
    SDL_memset(data + 400, 0x5A, 17);
    printf("memory: %016llx %016llx %d %d %d\n", drvHash(DRV_FNV, words, sizeof(words)), drvHash(DRV_FNV, data, 500),
           SDL_memcmp("abc", "abd", 3) < 0, SDL_memcmp("abc", "abc", 3), SDL_memcmp("b", "a", 1) > 0);
  }
  printf("swaps: %04x %08x %016llx %08x %04x %08x\n", (unsigned int)SDL_Swap16(0x1234), (unsigned int)SDL_Swap32(0x12345678u),
         (unsigned long long)SDL_Swap64(0x0123456789ABCDEFull), drvFloatBits(SDL_SwapFloat(1.5f)),
         (unsigned int)SDL_Swap16BE(0xABCD), (unsigned int)SDL_Swap32LE(0xA1B2C3D4u));
  printf("min max clamp: %d %d %d %d %d\n", SDL_min(3, -4), SDL_max(3, -4), SDL_clamp(15, 0, 10), SDL_clamp(-5, 0, 10),
         SDL_abs(-17));
}

static void testMath(void)
{
  static const double inputs[] = {0.0, -0.0, 0.5, -0.5, 1.0, -1.0, 2.0, 3.14159265358979, -2.718281828, 10.0,
                                  100.25, -1e-7, 1e10, 0.999999, 1.000001, 7.5, -7.5, 1e-300, 123456.789};
  unsigned long long hash = DRV_FNV;
  size_t i;
  drvSection("math");
  for (i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i++)
  {
    double x = inputs[i];
    float xf = (float)x;
    double ipart = 0;
    float ipartf = 0;
    printf("math %g: %016llx %016llx %016llx %016llx %016llx %016llx %016llx %016llx %016llx\n", x, drvDoubleBits(SDL_sin(x)),
           drvDoubleBits(SDL_cos(x)), drvDoubleBits(SDL_tan(x)), drvDoubleBits(SDL_atan(x)), drvDoubleBits(SDL_exp(x)),
           drvDoubleBits(SDL_sqrt(SDL_fabs(x))), drvDoubleBits(SDL_floor(x)), drvDoubleBits(SDL_ceil(x)),
           drvDoubleBits(SDL_round(x)));
    printf("  %016llx %016llx %016llx %016llx %016llx %ld %016llx", drvDoubleBits(SDL_log(SDL_fabs(x))),
           drvDoubleBits(SDL_log10(SDL_fabs(x))), drvDoubleBits(SDL_pow(x, 1.5)), drvDoubleBits(SDL_fmod(x, 0.75)),
           drvDoubleBits(SDL_trunc(x)), SDL_lround(x), drvDoubleBits(SDL_modf(x, &ipart)));
    printf(" %016llx %016llx %016llx %016llx %016llx %d %d\n", drvDoubleBits(ipart), drvDoubleBits(SDL_atan2(x, 0.3)),
           drvDoubleBits(SDL_asin(SDL_fmod(x, 1.0))), drvDoubleBits(SDL_acos(SDL_fmod(x, 1.0))),
           drvDoubleBits(SDL_scalbn(x, 5)), SDL_isinf(x * 1e300), SDL_isnan(SDL_sqrt(-1.0 - SDL_fabs(x))));
    printf("  f %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %ld", drvFloatBits(SDL_sinf(xf)),
           drvFloatBits(SDL_cosf(xf)), drvFloatBits(SDL_tanf(xf)), drvFloatBits(SDL_atanf(xf)), drvFloatBits(SDL_expf(xf)),
           drvFloatBits(SDL_sqrtf(SDL_fabsf(xf))), drvFloatBits(SDL_floorf(xf)), drvFloatBits(SDL_ceilf(xf)),
           drvFloatBits(SDL_roundf(xf)), drvFloatBits(SDL_logf(SDL_fabsf(xf))), drvFloatBits(SDL_powf(xf, 2.5f)),
           drvFloatBits(SDL_fmodf(xf, 0.75f)), SDL_lroundf(xf));
    printf(" %08x %08x %08x %08x %08x\n", drvFloatBits(SDL_modff(xf, &ipartf)), drvFloatBits(ipartf),
           drvFloatBits(SDL_copysignf(2.0f, xf)), drvFloatBits(SDL_truncf(xf)), drvFloatBits(SDL_scalbnf(xf, -3)));
    hash = drvHashValue(hash, (long long)drvDoubleBits(SDL_copysign(1.0, x)));
  }
  printf("copysign: %016llx\n", hash);
}

static void testEnvironment(void)
{
  SDL_Environment* env = SDL_CreateEnvironment(false);
  char** names;
  int i, count = 0;
  drvSection("environment");
  if (!env)
    drvFail("SDL_CreateEnvironment");
  printf("set %d", SDL_SetEnvironmentVariable(env, "DRV_ONE", "1", true));
  printf(" %d", SDL_SetEnvironmentVariable(env, "DRV_TWO", "two", true));
  printf(" %d", SDL_SetEnvironmentVariable(env, "DRV_ONE", "uno", false));
  printf(" %d", SDL_SetEnvironmentVariable(env, "DRV_THREE", "", true));
  printf(" get [%s] [%s] [%s] [%s]", drvText(SDL_GetEnvironmentVariable(env, "DRV_ONE")),
         drvText(SDL_GetEnvironmentVariable(env, "DRV_TWO")), drvText(SDL_GetEnvironmentVariable(env, "DRV_THREE")),
         drvText(SDL_GetEnvironmentVariable(env, "DRV_NONE")));
  printf(" unset %d", SDL_UnsetEnvironmentVariable(env, "DRV_TWO"));
  printf(" %d\n", SDL_GetEnvironmentVariable(env, "DRV_TWO") == NULL);
  names = SDL_GetEnvironmentVariables(env);
  for (i = 0; names && names[i]; i++)
    count++;
  if (names)
    SDL_qsort(names, (size_t)count, sizeof(char*), drvCompareNames);
  for (i = 0; i < count; i++)
    printf("variable [%s]\n", names[i]);
  SDL_free(names);
  SDL_DestroyEnvironment(env);
  printf("process: %d", SDL_setenv_unsafe("DRV_HARNESS_VARIABLE", "process value", 1));
  printf(" [%s]", drvText(SDL_getenv_unsafe("DRV_HARNESS_VARIABLE")));
  printf(" [%s]\n", drvText(SDL_GetEnvironmentVariable(SDL_GetEnvironment(), "DRV_HARNESS_VARIABLE")));
}

/* ---- hints and properties ---- */

static void SDLCALL drvHintChanged(void* userdata, const char* name, const char* oldValue, const char* newValue)
{
  printf("hint callback %s: %s [%s] -> [%s]\n", (const char*)userdata, name, drvText(oldValue), drvText(newValue));
}

static void testHints(void)
{
  drvSection("hints");
  printf("before [%s] %d\n", drvText(SDL_GetHint("DRV_HINT")), SDL_GetHintBoolean("DRV_HINT", true));
  SDL_AddHintCallback("DRV_HINT", drvHintChanged, (void*)"first");
  printf("set %d\n", SDL_SetHint("DRV_HINT", "0"));
  printf("get [%s] %d %d\n", drvText(SDL_GetHint("DRV_HINT")), SDL_GetHintBoolean("DRV_HINT", true),
         SDL_GetHintBoolean("DRV_HINT", false));
  printf("override %d\n", SDL_SetHintWithPriority("DRV_HINT", "1", SDL_HINT_OVERRIDE));
  printf("normal over override %d", SDL_SetHint("DRV_HINT", "normal"));
  printf(" [%s]\n", drvText(SDL_GetHint("DRV_HINT")));
  printf("default %d", SDL_SetHintWithPriority("DRV_HINT", "default", SDL_HINT_DEFAULT));
  printf(" [%s]\n", drvText(SDL_GetHint("DRV_HINT")));
  SDL_AddHintCallback("DRV_HINT", drvHintChanged, (void*)"second");
  printf("boolean words: %d", SDL_SetHintWithPriority("DRV_HINT", "false", SDL_HINT_OVERRIDE));
  printf(" %d", SDL_GetHintBoolean("DRV_HINT", true));
  printf(" %d", SDL_SetHintWithPriority("DRV_HINT", "TRUE", SDL_HINT_OVERRIDE));
  printf(" %d\n", SDL_GetHintBoolean("DRV_HINT", false));
  SDL_RemoveHintCallback("DRV_HINT", drvHintChanged, (void*)"first");
  printf("reset %d", SDL_ResetHint("DRV_HINT"));
  printf(" [%s]\n", drvText(SDL_GetHint("DRV_HINT")));
  SDL_RemoveHintCallback("DRV_HINT", drvHintChanged, (void*)"second");
  printf("set after removal %d\n", SDL_SetHint("DRV_HINT", "quiet"));
  printf("null name %d", SDL_SetHint(NULL, "x"));
  printf(": %s\n", drvError());
}

static void SDLCALL drvCleanup(void* userdata, void* value)
{
  printf("cleanup %s %d\n", (const char*)userdata, *(int*)value);
}

static void SDLCALL drvCollectName(void* userdata, SDL_PropertiesID props, const char* name)
{
  char** names = (char**)userdata;
  int i = 0;
  (void)props;
  while (names[i])
    i++;
  names[i] = SDL_strdup(name);
}

static void drvPrintProperties(SDL_PropertiesID props, const char* label)
{
  char* names[32] = {0};
  int i, count = 0;
  SDL_EnumerateProperties(props, drvCollectName, names);
  while (names[count])
    count++;
  SDL_qsort(names, (size_t)count, sizeof(char*), drvCompareNames);
  printf("properties %s:", label);
  for (i = 0; i < count; i++)
  {
    SDL_PropertyType type = SDL_GetPropertyType(props, names[i]);
    printf(" %s=%d:", names[i], (int)type);
    switch (type)
    {
    case SDL_PROPERTY_TYPE_STRING:
      printf("[%s]", drvText(SDL_GetStringProperty(props, names[i], NULL)));
      break;
    case SDL_PROPERTY_TYPE_NUMBER:
      printf("%lld", (long long)SDL_GetNumberProperty(props, names[i], -1));
      break;
    case SDL_PROPERTY_TYPE_FLOAT:
      printf("%08x", drvFloatBits(SDL_GetFloatProperty(props, names[i], -1)));
      break;
    case SDL_PROPERTY_TYPE_BOOLEAN:
      printf("%d", SDL_GetBooleanProperty(props, names[i], false));
      break;
    case SDL_PROPERTY_TYPE_POINTER:
      printf("pointer");
      break;
    default:
      printf("?");
      break;
    }
    SDL_free(names[i]);
  }
  printf("\n");
}

static void testProperties(void)
{
  static int first = 1, second = 2, third = 3;
  SDL_PropertiesID props = SDL_CreateProperties(), copy;
  drvSection("properties");
  if (!props)
    drvFail("SDL_CreateProperties");
  SDL_SetStringProperty(props, "name", "harness");
  SDL_SetNumberProperty(props, "number", -1234567890123LL);
  SDL_SetFloatProperty(props, "float", 3.75f);
  SDL_SetBooleanProperty(props, "flag", true);
  SDL_SetPointerPropertyWithCleanup(props, "owned", &first, drvCleanup, (void*)"owned");
  SDL_SetPointerProperty(props, "plain", &second);
  drvPrintProperties(props, "set");
  printf("pointer %d %d has %d %d\n", *(int*)SDL_GetPointerProperty(props, "owned", NULL),
         SDL_GetPointerProperty(props, "name", &third) == &third, SDL_HasProperty(props, "plain"),
         SDL_HasProperty(props, "nope"));
  SDL_SetPointerPropertyWithCleanup(props, "owned", &third, drvCleanup, (void*)"replaced");
  copy = SDL_CreateProperties();
  printf("copy %d\n", SDL_CopyProperties(props, copy));
  SDL_SetStringProperty(copy, "name", "copied");
  SDL_SetStringProperty(copy, "number", NULL);
  drvPrintProperties(copy, "copy");
  SDL_DestroyProperties(copy);
  /* (after the copy: SDL_CopyProperties copies the text a number, float or boolean read as a string keeps, and both
     sets of properties free it) */
  printf("conversions: [%s] %lld %08x %d | %lld %08x %d | %lld %08x [%s] | %d %lld [%s]\n",
         drvText(SDL_GetStringProperty(props, "number", "default")), (long long)SDL_GetNumberProperty(props, "float", 0),
         drvFloatBits(SDL_GetFloatProperty(props, "number", 0)), SDL_GetBooleanProperty(props, "number", false),
         (long long)SDL_GetNumberProperty(props, "flag", 7), drvFloatBits(SDL_GetFloatProperty(props, "flag", 7)),
         SDL_GetBooleanProperty(props, "name", false), (long long)SDL_GetNumberProperty(props, "name", 9),
         drvFloatBits(SDL_GetFloatProperty(props, "name", 9)), drvText(SDL_GetStringProperty(props, "float", "x")),
         SDL_GetBooleanProperty(props, "missing", true), (long long)SDL_GetNumberProperty(props, "missing", 42),
         drvText(SDL_GetStringProperty(props, "flag", "?")));
  printf("clear %d", SDL_ClearProperty(props, "float"));
  printf(" %d\n", SDL_ClearProperty(props, "float"));
  printf("lock %d\n", SDL_LockProperties(props));
  SDL_UnlockProperties(props);
  drvPrintProperties(props, "cleared");
  SDL_DestroyProperties(props);
  printf("destroyed: [%s]\n", drvText(SDL_GetStringProperty(props, "name", "gone")));
  printf("global %d\n", SDL_GetGlobalProperties() != 0);
}

/* ---- I/O streams ---- */

/* A stream of the program's own, as the game's SDLIOStreamToPackagePathAdapter: bytes in memory it reads, writes and
   seeks in pieces of at most 5 bytes, with a log of each call. */
typedef struct
{
  unsigned char data[300];
  Sint64 size;
  Sint64 at;
  int calls;
} DrvStream;

static Sint64 SDLCALL drvStreamSize(void* userdata) { return ((DrvStream*)userdata)->size; }

static Sint64 SDLCALL drvStreamSeek(void* userdata, Sint64 offset, SDL_IOWhence whence)
{
  DrvStream* stream = (DrvStream*)userdata;
  Sint64 base = whence == SDL_IO_SEEK_SET ? 0 : whence == SDL_IO_SEEK_CUR ? stream->at : stream->size;
  stream->calls++;
  if (base + offset < 0)
    return SDL_SetError("seek before the start: %lld", (long long)(base + offset)) ? 0 : -1;
  stream->at = base + offset;
  return stream->at;
}

static size_t SDLCALL drvStreamRead(void* userdata, void* ptr, size_t size, SDL_IOStatus* status)
{
  DrvStream* stream = (DrvStream*)userdata;
  size_t n = size > 5 ? 5 : size;
  stream->calls++;
  if (stream->at >= stream->size)
  {
    *status = SDL_IO_STATUS_EOF;
    return 0;
  }
  if ((Sint64)n > stream->size - stream->at)
    n = (size_t)(stream->size - stream->at);
  memcpy(ptr, stream->data + stream->at, n);
  stream->at += (Sint64)n;
  return n;
}

static size_t SDLCALL drvStreamWrite(void* userdata, const void* ptr, size_t size, SDL_IOStatus* status)
{
  DrvStream* stream = (DrvStream*)userdata;
  size_t n = size > 5 ? 5 : size;
  stream->calls++;
  if (stream->at + (Sint64)n > (Sint64)sizeof(stream->data))
  {
    *status = SDL_IO_STATUS_ERROR;
    SDL_SetError("the stream is full at %lld", (long long)stream->at);
    return 0;
  }
  memcpy(stream->data + stream->at, ptr, n);
  stream->at += (Sint64)n;
  if (stream->at > stream->size)
    stream->size = stream->at;
  return n;
}

static bool SDLCALL drvStreamFlush(void* userdata, SDL_IOStatus* status)
{
  (void)status;
  ((DrvStream*)userdata)->calls++;
  return true;
}

static bool SDLCALL drvStreamClose(void* userdata)
{
  printf("stream closed after %d calls, size %lld\n", ((DrvStream*)userdata)->calls, (long long)((DrvStream*)userdata)->size);
  return true;
}

static void drvPrintBytes(const unsigned char* bytes, size_t length)
{
  size_t i;
  printf("[");
  for (i = 0; i < length; i++)
    printf(bytes[i] >= 32 && bytes[i] < 127 && bytes[i] != '\\' ? "%c" : "\\x%02x", bytes[i]);
  printf("]");
}

/* Writes each endian value, then reads them back and the rest of the stream in odd pieces. */
static void drvExerciseStream(SDL_IOStream* io, const char* label)
{
  Uint8 u8 = 0;
  Sint8 s8 = 0;
  Uint16 u16 = 0;
  Sint16 s16 = 0;
  Uint32 u32 = 0;
  Sint32 s32 = 0;
  Uint64 u64 = 0;
  Sint64 s64 = 0;
  unsigned char buffer[64];
  size_t n;
  long long tell, size;
  int ok = 1;
  ok &= SDL_WriteU8(io, 0xA5);
  ok &= SDL_WriteS8(io, -100);
  ok &= SDL_WriteU16LE(io, 0x1234);
  ok &= SDL_WriteS16LE(io, -2);
  ok &= SDL_WriteU16BE(io, 0x1234);
  ok &= SDL_WriteS16BE(io, -3);
  ok &= SDL_WriteU32LE(io, 0xDEADBEEFu);
  ok &= SDL_WriteS32LE(io, -123456);
  ok &= SDL_WriteU32BE(io, 0xDEADBEEFu);
  ok &= SDL_WriteS32BE(io, -654321);
  ok &= SDL_WriteU64LE(io, 0x0123456789ABCDEFull);
  ok &= SDL_WriteS64LE(io, -1234567890123LL);
  ok &= SDL_WriteU64BE(io, 0x0123456789ABCDEFull);
  ok &= SDL_WriteS64BE(io, -9876543210LL);
  n = SDL_IOprintf(io, "%s %d %05.1f|", label, 77, 2.5);
  tell = (long long)SDL_TellIO(io);
  size = (long long)SDL_GetIOSize(io);
  printf("%s: writes %d printf %d tell %lld size %lld status %d\n", label, ok, (int)n, tell, size, (int)SDL_GetIOStatus(io));
  ok = SDL_FlushIO(io);
  printf("%s: flush %d seek %lld\n", label, ok, (long long)SDL_SeekIO(io, 0, SDL_IO_SEEK_SET));
  ok = 1;
  ok &= SDL_ReadU8(io, &u8);
  ok &= SDL_ReadS8(io, &s8);
  printf("%s: %d %02x %d", label, ok, u8, s8);
  ok &= SDL_ReadU16LE(io, &u16);
  ok &= SDL_ReadS16LE(io, &s16);
  printf(" %04x %d", u16, s16);
  ok &= SDL_ReadU16BE(io, &u16);
  ok &= SDL_ReadS16BE(io, &s16);
  printf(" %04x %d", u16, s16);
  ok &= SDL_ReadU32LE(io, &u32);
  ok &= SDL_ReadS32LE(io, &s32);
  printf(" %08x %d", (unsigned int)u32, (int)s32);
  ok &= SDL_ReadU32BE(io, &u32);
  ok &= SDL_ReadS32BE(io, &s32);
  printf(" %08x %d", (unsigned int)u32, (int)s32);
  ok &= SDL_ReadU64LE(io, &u64);
  ok &= SDL_ReadS64LE(io, &s64);
  printf(" %016llx %lld", (unsigned long long)u64, (long long)s64);
  ok &= SDL_ReadU64BE(io, &u64);
  ok &= SDL_ReadS64BE(io, &s64);
  printf(" %016llx %lld %d\n", (unsigned long long)u64, (long long)s64, ok);
  n = SDL_ReadIO(io, buffer, 7);
  printf("%s: read %d ", label, (int)n);
  drvPrintBytes(buffer, n);
  n = SDL_ReadIO(io, buffer, sizeof(buffer));
  printf(" read %d ", (int)n);
  drvPrintBytes(buffer, n);
  printf(" status %d", (int)SDL_GetIOStatus(io));
  ok = SDL_ReadU32LE(io, &u32);
  printf(" more %d status %d", ok, (int)SDL_GetIOStatus(io));
  printf(" seek end %lld", (long long)SDL_SeekIO(io, -4, SDL_IO_SEEK_END));
  printf(" cur %lld", (long long)SDL_SeekIO(io, -2, SDL_IO_SEEK_CUR));
  n = SDL_ReadIO(io, buffer, 10);
  printf(" read %d ", (int)n);
  drvPrintBytes(buffer, n);
  printf(" tell %lld\n", (long long)SDL_TellIO(io));
}

static void testStreams(void)
{
  static const SDL_IOStreamInterface drvInterface = {sizeof(SDL_IOStreamInterface), drvStreamSize, drvStreamSeek, drvStreamRead,
                                                     drvStreamWrite, drvStreamFlush, drvStreamClose};
  unsigned char memory[128];
  static DrvStream stream;
  SDL_IOStream* io;
  size_t size = 0;
  void* loaded;
  unsigned long long hash;
  bool closed;
  drvSection("I/O streams");
  memset(memory, 0, sizeof(memory));
  io = SDL_IOFromMem(memory, sizeof(memory));
  drvExerciseStream(io, "memory");
  hash = drvHash(DRV_FNV, memory, sizeof(memory));
  closed = SDL_CloseIO(io);
  printf("memory: %016llx close %d\n", hash, closed);
  io = SDL_IOFromConstMem(memory, 60);
  printf("const: size %lld", (long long)SDL_GetIOSize(io));
  printf(" write %d", (int)SDL_WriteIO(io, "x", 1));
  printf(" status %d", (int)SDL_GetIOStatus(io));
  loaded = SDL_LoadFile_IO(io, &size, true);
  printf(" loaded %d %016llx\n", (int)size, drvHash(DRV_FNV, loaded, size));
  SDL_free(loaded);
  io = SDL_IOFromDynamicMem();
  drvExerciseStream(io, "dynamic");
  printf("dynamic: properties %d", SDL_GetIOProperties(io) != 0);
  printf(" seek %lld", (long long)SDL_SeekIO(io, 0, SDL_IO_SEEK_SET));
  loaded = SDL_LoadFile_IO(io, &size, true);
  printf(" loaded %d %016llx\n", (int)size, drvHash(DRV_FNV, loaded, size));
  SDL_free(loaded);
  io = SDL_OpenIO(&drvInterface, &stream);
  if (!io)
    drvFail("SDL_OpenIO");
  drvExerciseStream(io, "own");
  printf("own: seek before %lld", (long long)SDL_SeekIO(io, -1000, SDL_IO_SEEK_CUR));
  printf(": %s\n", drvError());
  printf("own: save %d", SDL_SaveFile_IO(io, memory, 120, false));
  printf(" status %d", (int)SDL_GetIOStatus(io));
  printf(" tell %lld", (long long)SDL_TellIO(io));
  printf(": %s\n", drvError());
  hash = drvHash(DRV_FNV, stream.data, (size_t)stream.size);
  closed = SDL_CloseIO(io); /* (which prints the stream's close) */
  printf("own: %016llx close %d\n", hash, closed);
  printf("null: %d", SDL_GetIOSize(NULL) < 0);
  printf(" %s\n", drvError());
}

/* ---- rectangles ---- */

static void drvRandomRect(SDL_Rect* rect)
{
  rect->x = drvBetween(-20, 20);
  rect->y = drvBetween(-20, 20);
  rect->w = drvBetween(-2, 25);
  rect->h = drvBetween(-2, 25);
}

static void testRects(void)
{
  unsigned long long hash = DRV_FNV, fhash = DRV_FNV;
  int i;
  drvSection("rectangles");
  for (i = 0; i < 4000; i++)
  {
    SDL_Rect a, b, result = {0, 0, 0, 0};
    SDL_FRect fa, fb, fresult = {0, 0, 0, 0};
    SDL_Point points[6] = {{0, 0}};
    SDL_FPoint fpoints[6] = {{0, 0}};
    int count = drvBetween(0, 6), k, x1, y1, x2, y2;
    float fx1, fy1, fx2, fy2;
    bool r1, r2, r3, r4, r5;
    drvRandomRect(&a);
    drvRandomRect(&b);
    fa.x = (float)a.x + 0.25f;
    fa.y = (float)a.y - 0.5f;
    fa.w = (float)a.w * 0.75f;
    fa.h = (float)a.h * 1.25f;
    fb.x = (float)b.x;
    fb.y = (float)b.y + 0.125f;
    fb.w = (float)b.w;
    fb.h = (float)b.h * 0.5f;
    for (k = 0; k < count; k++)
    {
      points[k].x = drvBetween(-30, 30);
      points[k].y = drvBetween(-30, 30);
      fpoints[k].x = (float)points[k].x * 0.5f;
      fpoints[k].y = (float)points[k].y * 1.5f;
    }
    r1 = SDL_HasRectIntersection(&a, &b);
    r2 = SDL_GetRectIntersection(&a, &b, &result);
    hash = drvHashValue(hash, r1 * 2 + r2);
    hash = drvHash(hash, &result, sizeof(result));
    r3 = SDL_GetRectUnion(&a, &b, &result);
    hash = drvHashValue(hash, r3);
    hash = drvHash(hash, &result, sizeof(result));
    r4 = SDL_GetRectEnclosingPoints(points, count, (i & 1) ? &a : NULL, &result);
    hash = drvHashValue(hash, r4);
    if (r4)
      hash = drvHash(hash, &result, sizeof(result));
    x1 = drvBetween(-40, 40);
    y1 = drvBetween(-40, 40);
    x2 = drvBetween(-40, 40);
    y2 = drvBetween(-40, 40);
    r5 = SDL_GetRectAndLineIntersection(&a, &x1, &y1, &x2, &y2);
    hash = drvHashValue(hash, r5);
    hash = drvHashValue(hash, ((long long)x1 << 48) ^ ((long long)y1 << 32) ^ ((long long)x2 << 16) ^ y2);
    hash = drvHashValue(hash, SDL_RectEmpty(&a) + 2 * SDL_RectsEqual(&a, &b) + 4 * SDL_PointInRect(&points[0], &b));
    r1 = SDL_HasRectIntersectionFloat(&fa, &fb);
    r2 = SDL_GetRectIntersectionFloat(&fa, &fb, &fresult);
    fhash = drvHashValue(fhash, r1 * 2 + r2);
    fhash = drvHash(fhash, &fresult, sizeof(fresult));
    r3 = SDL_GetRectUnionFloat(&fa, &fb, &fresult);
    fhash = drvHashValue(fhash, r3);
    fhash = drvHash(fhash, &fresult, sizeof(fresult));
    r4 = SDL_GetRectEnclosingPointsFloat(fpoints, count, (i & 2) ? &fa : NULL, &fresult);
    fhash = drvHashValue(fhash, r4);
    if (r4)
      fhash = drvHash(fhash, &fresult, sizeof(fresult));
    fx1 = (float)drvBetween(-40, 40) * 0.75f;
    fy1 = (float)drvBetween(-40, 40) * 0.75f;
    fx2 = (float)drvBetween(-40, 40) * 0.75f;
    fy2 = (float)drvBetween(-40, 40) * 0.75f;
    r5 = SDL_GetRectAndLineIntersectionFloat(&fa, &fx1, &fy1, &fx2, &fy2);
    fhash = drvHashValue(fhash, r5);
    fhash = drvHashValue(fhash, ((long long)drvFloatBits(fx1) << 32) ^ drvFloatBits(fy1));
    fhash = drvHashValue(fhash, ((long long)drvFloatBits(fx2) << 32) ^ drvFloatBits(fy2));
    fhash = drvHashValue(fhash,
                         SDL_RectEmptyFloat(&fa) + 2 * SDL_RectsEqualFloat(&fa, &fb) + 4 * SDL_PointInRectFloat(&fpoints[0],
                                                                                                                &fb));
    if (i < 12)
      printf("rect %d: %d,%d %dx%d & %d,%d %dx%d -> %d %d %d %d %d: %d,%d %dx%d line %d,%d-%d,%d\n", i, a.x, a.y, a.w, a.h, b.x,
             b.y, b.w, b.h, r1, r2, r3, r4, r5, result.x, result.y, result.w, result.h, x1, y1, x2, y2);
  }
  printf("rects: %016llx float %016llx\n", hash, fhash);
  {
    SDL_Rect big = {-2147483647, -2147483647, 2147483647, 2147483647}, other = {0, 0, 2147483647, 2147483647};
    SDL_Rect result = {1, 2, 3, 4};
    printf("overflow: %d", SDL_GetRectIntersection(&big, &other, &result));
    printf(" %d", SDL_GetRectUnion(&big, &other, &result));
    printf(" %d %d %d %d: %s\n", result.x, result.y, result.w, result.h, drvError());
  }
}

/* ---- pixel formats and surfaces ---- */

static const SDL_PixelFormat drvFormats[] = {
  SDL_PIXELFORMAT_INDEX1LSB, SDL_PIXELFORMAT_INDEX1MSB, SDL_PIXELFORMAT_INDEX2LSB, SDL_PIXELFORMAT_INDEX2MSB,
  SDL_PIXELFORMAT_INDEX4LSB, SDL_PIXELFORMAT_INDEX4MSB, SDL_PIXELFORMAT_INDEX8, SDL_PIXELFORMAT_RGB332,
  SDL_PIXELFORMAT_XRGB4444, SDL_PIXELFORMAT_XBGR4444, SDL_PIXELFORMAT_XRGB1555, SDL_PIXELFORMAT_XBGR1555,
  SDL_PIXELFORMAT_ARGB4444, SDL_PIXELFORMAT_RGBA4444, SDL_PIXELFORMAT_ABGR4444, SDL_PIXELFORMAT_BGRA4444,
  SDL_PIXELFORMAT_ARGB1555, SDL_PIXELFORMAT_RGBA5551, SDL_PIXELFORMAT_ABGR1555, SDL_PIXELFORMAT_BGRA5551,
  SDL_PIXELFORMAT_RGB565, SDL_PIXELFORMAT_BGR565, SDL_PIXELFORMAT_RGB24, SDL_PIXELFORMAT_BGR24,
  SDL_PIXELFORMAT_XRGB8888, SDL_PIXELFORMAT_RGBX8888, SDL_PIXELFORMAT_XBGR8888, SDL_PIXELFORMAT_BGRX8888,
  SDL_PIXELFORMAT_ARGB8888, SDL_PIXELFORMAT_RGBA8888, SDL_PIXELFORMAT_ABGR8888, SDL_PIXELFORMAT_BGRA8888,
  SDL_PIXELFORMAT_XRGB2101010, SDL_PIXELFORMAT_XBGR2101010, SDL_PIXELFORMAT_ARGB2101010, SDL_PIXELFORMAT_ABGR2101010,
  SDL_PIXELFORMAT_RGB48, SDL_PIXELFORMAT_BGR48, SDL_PIXELFORMAT_RGBA64, SDL_PIXELFORMAT_ARGB64, SDL_PIXELFORMAT_BGRA64,
  SDL_PIXELFORMAT_ABGR64, SDL_PIXELFORMAT_RGB48_FLOAT, SDL_PIXELFORMAT_BGR48_FLOAT, SDL_PIXELFORMAT_RGBA64_FLOAT,
  SDL_PIXELFORMAT_ARGB64_FLOAT, SDL_PIXELFORMAT_BGRA64_FLOAT, SDL_PIXELFORMAT_ABGR64_FLOAT, SDL_PIXELFORMAT_RGB96_FLOAT,
  SDL_PIXELFORMAT_BGR96_FLOAT, SDL_PIXELFORMAT_RGBA128_FLOAT, SDL_PIXELFORMAT_ARGB128_FLOAT, SDL_PIXELFORMAT_BGRA128_FLOAT,
  SDL_PIXELFORMAT_ABGR128_FLOAT};
#define DRV_FORMATS ((int)(sizeof(drvFormats) / sizeof(drvFormats[0])))

static const SDL_PixelFormat drvYUVFormats[] = {SDL_PIXELFORMAT_YV12, SDL_PIXELFORMAT_IYUV, SDL_PIXELFORMAT_YUY2,
                                                SDL_PIXELFORMAT_UYVY, SDL_PIXELFORMAT_YVYU, SDL_PIXELFORMAT_NV12,
                                                SDL_PIXELFORMAT_NV21, SDL_PIXELFORMAT_P010};

static const char* drvFormatName(SDL_PixelFormat format)
{
  const char* name = SDL_GetPixelFormatName(format);
  return strncmp(name, "SDL_PIXELFORMAT_", 16) == 0 ? name + 16 : name;
}

/* (whether SDL converts or blits pixels of FROM's format, of fewer bits than a byte, into TO's with
   SDL_Blit_Slow_Float, which it takes where either has more than 4 bytes a pixel or their colorspaces differ, a 10-bit
   format's HDR10 from sRGB: its ReadFloatPixel reads such a pixel as a byte at its x, past its row and, in the last
   rows, past the surface's memory) */
static bool drvSlowFloatOfBits(SDL_PixelFormat from, SDL_PixelFormat to)
{
  return SDL_BITSPERPIXEL(from) < 8 && (SDL_BYTESPERPIXEL(to) > 4 || SDL_ISPIXELFORMAT_10BIT(to));
}

/* A surface's rows, its pitch's bytes each (SDL clears a new surface's memory, and each of the harness's own). */
static unsigned long long drvSurfaceHash(SDL_Surface* surface)
{
  unsigned long long hash = DRV_FNV;
  int y;
  if (!surface)
    return 0;
  if (!SDL_LockSurface(surface))
    return 1;
  hash = drvHashValue(hash, surface->w);
  hash = drvHashValue(hash, surface->h);
  for (y = 0; y < surface->h; y++)
    hash = drvHash(hash, (const unsigned char*)surface->pixels + (size_t)y * (size_t)surface->pitch, (size_t)surface->pitch);
  SDL_UnlockSurface(surface);
  return hash;
}

static SDL_Palette* drvPalette(int colors)
{
  SDL_Palette* palette = SDL_CreatePalette(colors);
  SDL_Color entries[256];
  int i;
  for (i = 0; i < colors; i++)
  {
    entries[i].r = (Uint8)(i * 37);
    entries[i].g = (Uint8)(255 - i * 11);
    entries[i].b = (Uint8)(i * i);
    entries[i].a = (Uint8)(i & 1 ? 255 : 128 + i / 2);
  }
  SDL_SetPaletteColors(palette, entries, 0, colors);
  return palette;
}

/* An ARGB8888 picture of gradients, its alpha of each value, some pixels opaque and some clear. */
static SDL_Surface* drvPicture(int w, int h)
{
  SDL_Surface* surface = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_ARGB8888);
  int x, y;
  if (!surface)
    drvFail("SDL_CreateSurface");
  for (y = 0; y < h; y++)
    for (x = 0; x < w; x++)
    {
      Uint32 r = (Uint32)(x * 255 / (w > 1 ? w - 1 : 1)), g = (Uint32)(y * 255 / (h > 1 ? h - 1 : 1));
      Uint32 b = (Uint32)((x * y * 7 + 13) & 255), a = (Uint32)(((x + y) * 16) & 255);
      if ((x + 2 * y) % 7 == 0)
        a = 255;
      if ((3 * x + y) % 11 == 0)
        a = 0;
      ((Uint32*)((Uint8*)surface->pixels + y * surface->pitch))[x] = (a << 24) | (r << 16) | (g << 8) | b;
    }
  return surface;
}

static SDL_Surface* drvPictureAs(int w, int h, SDL_PixelFormat format)
{
  SDL_Surface* picture = drvPicture(w, h);
  SDL_Surface* converted;
  if (format == SDL_PIXELFORMAT_ARGB8888)
    return picture;
  if (SDL_ISPIXELFORMAT_INDEXED(format) && SDL_BITSPERPIXEL(format) < 8)
  {
    /* (SDL blits into no format of fewer bits than a byte: the indices are written as bytes of a pattern) */
    SDL_Palette* palette = drvPalette(1 << SDL_BITSPERPIXEL(format));
    int x, y;
    converted = SDL_CreateSurface(w, h, format);
    if (!converted)
      drvFail("SDL_CreateSurface");
    SDL_SetSurfacePalette(converted, palette);
    SDL_DestroyPalette(palette);
    for (y = 0; y < h; y++)
      for (x = 0; x < converted->pitch; x++)
        ((Uint8*)converted->pixels)[y * converted->pitch + x] = (Uint8)(x * 37 + y * 11 + (x * y >> 2));
    SDL_DestroySurface(picture);
    return converted;
  }
  if (SDL_ISPIXELFORMAT_INDEXED(format))
  {
    SDL_Palette* palette = drvPalette(1 << SDL_BITSPERPIXEL(format));
    converted = SDL_ConvertSurfaceAndColorspace(picture, format, palette, SDL_COLORSPACE_SRGB, 0);
    SDL_DestroyPalette(palette);
  }
  else
    converted = SDL_ConvertSurface(picture, format);
  SDL_DestroySurface(picture);
  if (!converted)
    drvFail("SDL_ConvertSurface");
  return converted;
}

static void testPixelFormats(void)
{
  static const SDL_PixelFormat others[] = {SDL_PIXELFORMAT_UNKNOWN, SDL_PIXELFORMAT_YV12, SDL_PIXELFORMAT_IYUV,
                                           SDL_PIXELFORMAT_YUY2, SDL_PIXELFORMAT_UYVY, SDL_PIXELFORMAT_YVYU, SDL_PIXELFORMAT_NV12,
                                           SDL_PIXELFORMAT_NV21, SDL_PIXELFORMAT_P010, SDL_PIXELFORMAT_EXTERNAL_OES,
                                           SDL_PIXELFORMAT_MJPG, (SDL_PixelFormat)0x12345678};
  static const Uint8 colors[][4] = {{0, 0, 0, 0}, {255, 255, 255, 255}, {255, 0, 0, 128}, {1, 2, 3, 4}, {127, 128, 129, 254},
                                    {200, 100, 50, 25}};
  int i, k;
  drvSection("pixel formats");
  for (i = 0; i < DRV_FORMATS + (int)(sizeof(others) / sizeof(others[0])); i++)
  {
    SDL_PixelFormat format = i < DRV_FORMATS ? drvFormats[i] : others[i - DRV_FORMATS];
    int bpp = 0;
    Uint32 r = 0, g = 0, b = 0, a = 0;
    bool masks = SDL_GetMasksForPixelFormat(format, &bpp, &r, &g, &b, &a);
    const SDL_PixelFormatDetails* details = SDL_GetPixelFormatDetails(format);
    printf("format %08x %s: masks %d %d %08x %08x %08x %08x -> %s", (unsigned int)format, drvFormatName(format), masks, bpp,
           (unsigned int)r, (unsigned int)g, (unsigned int)b, (unsigned int)a,
           drvFormatName(SDL_GetPixelFormatForMasks(bpp, r, g, b, a)));
    printf(" flags %d%d%d%d%d%d%d bytes %d bits %d", SDL_ISPIXELFORMAT_INDEXED(format), SDL_ISPIXELFORMAT_PACKED(format),
           SDL_ISPIXELFORMAT_ARRAY(format), SDL_ISPIXELFORMAT_10BIT(format), SDL_ISPIXELFORMAT_FLOAT(format),
           SDL_ISPIXELFORMAT_ALPHA(format), SDL_ISPIXELFORMAT_FOURCC(format), (int)SDL_BYTESPERPIXEL(format),
           (int)SDL_BITSPERPIXEL(format));
    if (details)
      printf(" details %d %d %d%d%d%d %d,%d,%d,%d", details->bits_per_pixel, details->bytes_per_pixel, details->Rbits,
             details->Gbits, details->Bbits, details->Abits, details->Rshift, details->Gshift, details->Bshift, details->Ashift);
    else
      printf(" no details: %s", drvError());
    if (details && !SDL_ISPIXELFORMAT_FOURCC(format) && details->bits_per_pixel <= 32)
    {
      SDL_Palette* palette = SDL_ISPIXELFORMAT_INDEXED(format) ? drvPalette(1 << details->bits_per_pixel) : NULL;
      printf(" mapped");
      for (k = 0; k < (int)(sizeof(colors) / sizeof(colors[0])); k++)
      {
        Uint32 pixel = SDL_MapRGBA(details, palette, colors[k][0], colors[k][1], colors[k][2], colors[k][3]);
        Uint32 opaque = SDL_MapRGB(details, palette, colors[k][0], colors[k][1], colors[k][2]);
        Uint8 cr = 0, cg = 0, cb = 0, ca = 0;
        SDL_GetRGBA(pixel, details, palette, &cr, &cg, &cb, &ca);
        printf(" %x:%d,%d,%d,%d", (unsigned int)pixel, cr, cg, cb, ca);
        SDL_GetRGB(opaque, details, palette, &cr, &cg, &cb);
        printf("/%x:%d,%d,%d", (unsigned int)opaque, cr, cg, cb);
      }
      SDL_DestroyPalette(palette);
    }
    printf("\n");
  }
  printf("for masks: %s %s %s\n", drvFormatName(SDL_GetPixelFormatForMasks(32, 0xFF, 0xFF00, 0xFF0000, 0)),
         drvFormatName(SDL_GetPixelFormatForMasks(16, 0x7C00, 0x3E0, 0x1F, 0x8000)),
         drvFormatName(SDL_GetPixelFormatForMasks(24, 1, 2, 4, 0)));
}

static void testConversions(void)
{
  SDL_Surface* picture = drvPicture(37, 23);
  SDL_Surface* converted[DRV_FORMATS];
  int i, k;
  drvSection("surface conversions");
  printf("picture %016llx\n", drvSurfaceHash(picture));
  for (i = 0; i < DRV_FORMATS; i++)
  {
    SDL_Surface* back;
    SDL_Surface* wide;
    Uint8 r = 0, g = 0, b = 0, a = 0;
    float fr = 0, fg = 0, fb = 0, fa = 0;
    converted[i] = drvPictureAs(37, 23, drvFormats[i]);
    back = SDL_ConvertSurface(converted[i], SDL_PIXELFORMAT_ARGB8888);
    wide = NULL;
    if (!drvSlowFloatOfBits(drvFormats[i], SDL_PIXELFORMAT_RGBA128_FLOAT))
      wide = SDL_ConvertSurface(converted[i], SDL_PIXELFORMAT_RGBA128_FLOAT);
    printf("convert %s: pitch %d %016llx back %016llx float %016llx", drvFormatName(drvFormats[i]), converted[i]->pitch,
           drvSurfaceHash(converted[i]), drvSurfaceHash(back), drvSurfaceHash(wide));
    SDL_ReadSurfacePixel(converted[i], 5, 7, &r, &g, &b, &a);
    SDL_ReadSurfacePixelFloat(converted[i], 30, 20, &fr, &fg, &fb, &fa);
    printf(" read %d,%d,%d,%d %08x,%08x,%08x,%08x", r, g, b, a, drvFloatBits(fr), drvFloatBits(fg), drvFloatBits(fb),
           drvFloatBits(fa));
    SDL_WriteSurfacePixel(converted[i], 1, 1, 10, 200, 30, 128);
    SDL_WriteSurfacePixelFloat(converted[i], 2, 1, 0.25f, 1.5f, -0.5f, 0.75f);
    printf(" written %016llx\n", drvSurfaceHash(converted[i]));
    SDL_DestroySurface(back);
    SDL_DestroySurface(wide);
  }
  for (i = 0; i < DRV_FORMATS; i++)
  {
    unsigned long long hash = DRV_FNV;
    for (k = 0; k < DRV_FORMATS; k++)
    {
      SDL_Surface* to;
      if (drvSlowFloatOfBits(drvFormats[i], drvFormats[k]))
        continue;
      if (SDL_ISPIXELFORMAT_INDEXED(drvFormats[k]))
      {
        SDL_Palette* palette = drvPalette(1 << SDL_BITSPERPIXEL(drvFormats[k]));
        to = SDL_ConvertSurfaceAndColorspace(converted[i], drvFormats[k], palette, SDL_COLORSPACE_SRGB, 0);
        SDL_DestroyPalette(palette);
      }
      else
        to = SDL_ConvertSurface(converted[i], drvFormats[k]);
      hash = drvHashValue(hash, (long long)drvSurfaceHash(to));
      SDL_DestroySurface(to);
    }
    printf("from %s: %016llx\n", drvFormatName(drvFormats[i]), hash);
  }
  for (i = 0; i < DRV_FORMATS; i++)
  {
    static const SDL_Colorspace spaces[] = {SDL_COLORSPACE_SRGB_LINEAR, SDL_COLORSPACE_HDR10, SDL_COLORSPACE_BT709_FULL};
    SDL_Surface* duplicate = SDL_DuplicateSurface(converted[i]);
    printf("colorspaces %s: %08x", drvFormatName(drvFormats[i]), (unsigned int)SDL_GetSurfaceColorspace(converted[i]));
    for (k = 0; k < 3; k++)
    {
      SDL_Surface* to = NULL;
      SDL_Surface* back = NULL;
      if (!drvSlowFloatOfBits(drvFormats[i], SDL_PIXELFORMAT_RGBA64_FLOAT))
        to = SDL_ConvertSurfaceAndColorspace(converted[i], SDL_PIXELFORMAT_RGBA64_FLOAT, NULL, spaces[k], 0);
      if (to)
        back = SDL_ConvertSurfaceAndColorspace(to, drvFormats[i], SDL_GetSurfacePalette(converted[i]), SDL_COLORSPACE_SRGB, 0);
      printf(" %016llx %016llx", drvSurfaceHash(to), drvSurfaceHash(back));
      SDL_DestroySurface(to);
      SDL_DestroySurface(back);
    }
    printf(" premultiplied %d", SDL_PremultiplySurfaceAlpha(duplicate, false));
    printf(" %016llx", drvSurfaceHash(duplicate));
    /* (the linear one converts the pixels to ARGB128_FLOAT and back) */
    if (!drvSlowFloatOfBits(drvFormats[i], SDL_PIXELFORMAT_ARGB128_FLOAT))
      printf(" linear %d", SDL_PremultiplySurfaceAlpha(duplicate, true));
    printf(" %016llx\n", drvSurfaceHash(duplicate));
    SDL_DestroySurface(duplicate);
  }
  {
    Uint32 premultiplied[37 * 23];
    printf("premultiply pixels %d", SDL_PremultiplyAlpha(37, 23, SDL_PIXELFORMAT_ARGB8888, picture->pixels, picture->pitch,
                                                       SDL_PIXELFORMAT_ABGR8888, premultiplied, 37 * 4, false));
    printf(" %016llx\n", drvHash(DRV_FNV, premultiplied, sizeof(premultiplied)));
  }
  {
    /* Half floats of each kind as floats (infinities, the largest, denormals, -0), and floats as half floats, which
       SDL rounds to the nearest (infinity past the largest, a tie to the even one, 0 below the smallest denormal): a
       surface of each, made from its bits, converted to the other's format (no NaN: a float operation's NaN is the
       processor's). */
    static const Uint16 halves[16] = {0x7C00, 0xFC00, 0x7BFF, 0x0001, 0x03FF, 0x0400, 0x8000, 0x3C00,
                                      0x3555, 0xC000, 0x8001, 0x5640, 0x0000, 0x7BFE, 0xBC00, 0x2E66};
    static const Uint32 floats[16] = {0x7F800000, 0xFF800000, 0x477FE000, 0x477FF000, 0x477FEF00, 0x322BCC77, 0x33800000,
                                      0x33000000, 0x33400000, 0x2EDBE6FF, 0x80000000, 0x3DCCCCCD, 0x45001000, 0xC788B800,
                                      0x38800000, 0x7149F2CA};
    SDL_Surface* from = SDL_CreateSurfaceFrom(4, 1, SDL_PIXELFORMAT_RGBA64_FLOAT, (void*)halves, (int)sizeof(halves));
    SDL_Surface* to = SDL_ConvertSurface(from, SDL_PIXELFORMAT_RGBA128_FLOAT);
    printf("halves as floats:");
    for (k = 0; to && k < 16; k++)
      printf(" %08x", (unsigned int)((const Uint32*)to->pixels)[k]);
    SDL_DestroySurface(to);
    SDL_DestroySurface(from);
    from = SDL_CreateSurfaceFrom(4, 1, SDL_PIXELFORMAT_RGBA128_FLOAT, (void*)floats, (int)sizeof(floats));
    to = SDL_ConvertSurface(from, SDL_PIXELFORMAT_RGBA64_FLOAT);
    printf("\nfloats as halves:");
    for (k = 0; to && k < 16; k++)
      printf(" %04x", (unsigned int)((const Uint16*)to->pixels)[k]);
    printf("\n");
    SDL_DestroySurface(to);
    SDL_DestroySurface(from);
  }
  {
    /* (a surface's properties go with it: the cleanup of one runs in SDL_DestroySurface) */
    static int value = 3;
    SDL_Surface* surface = SDL_CreateSurface(2, 2, SDL_PIXELFORMAT_ARGB8888);
    SDL_SetPointerPropertyWithCleanup(SDL_GetSurfaceProperties(surface), "drv", &value, drvCleanup, (void*)"with its surface");
    printf("destroy surface: ");
    SDL_DestroySurface(surface);
    printf("destroyed\n");
  }
  for (i = 0; i < DRV_FORMATS; i++)
    SDL_DestroySurface(converted[i]);
  SDL_DestroySurface(picture);
}

static void testYUV(void)
{
  static const SDL_Colorspace spaces[] = {SDL_COLORSPACE_BT601_LIMITED, SDL_COLORSPACE_JPEG, SDL_COLORSPACE_BT709_LIMITED,
                                          SDL_COLORSPACE_BT709_FULL, SDL_COLORSPACE_BT2020_LIMITED};
  static const SDL_PixelFormat rgbs[] = {SDL_PIXELFORMAT_ARGB8888, SDL_PIXELFORMAT_XBGR8888, SDL_PIXELFORMAT_RGB565,
                                         SDL_PIXELFORMAT_RGB24, SDL_PIXELFORMAT_RGBA64_FLOAT, SDL_PIXELFORMAT_XRGB2101010};
  SDL_Surface* picture = drvPicture(36, 22);
  static unsigned char yuv[36 * 22 * 8], other[36 * 22 * 8], rgb[36 * 22 * 16];
  int i, k, s, j;
  drvSection("YUV");
  for (i = 0; i < (int)(sizeof(drvYUVFormats) / sizeof(drvYUVFormats[0])); i++)
    for (s = 0; s < (int)(sizeof(spaces) / sizeof(spaces[0])); s++)
    {
      SDL_PixelFormat format = drvYUVFormats[i];
      int pitch = format == SDL_PIXELFORMAT_YUY2 || format == SDL_PIXELFORMAT_UYVY || format == SDL_PIXELFORMAT_YVYU ||
                  format == SDL_PIXELFORMAT_P010 ? 36 * 2 : 36;
      bool ok;
      memset(yuv, 0, sizeof(yuv));
      ok = SDL_ConvertPixelsAndColorspace(36, 22, SDL_PIXELFORMAT_ARGB8888, SDL_COLORSPACE_SRGB, 0, picture->pixels,
                                          picture->pitch, format, spaces[s], 0, yuv, pitch);
      printf("yuv %s %08x: %d %016llx", drvFormatName(format), (unsigned int)spaces[s], ok, drvHash(DRV_FNV, yuv, sizeof(yuv)));
      if (!ok)
        printf(" (%s)", drvError());
      for (k = 0; k < (int)(sizeof(rgbs) / sizeof(rgbs[0])); k++)
      {
        int rgbPitch = 36 * SDL_BYTESPERPIXEL(rgbs[k]);
        memset(rgb, 0, sizeof(rgb));
        ok = SDL_ConvertPixelsAndColorspace(36, 22, format, spaces[s], 0, yuv, pitch, rgbs[k],
                                            SDL_ISPIXELFORMAT_FLOAT(rgbs[k]) ? SDL_COLORSPACE_SRGB_LINEAR : SDL_COLORSPACE_SRGB,
                                            0, rgb, rgbPitch);
        printf(" %d:%016llx", ok, drvHash(DRV_FNV, rgb, (size_t)(rgbPitch * 22)));
      }
      for (j = 0; j < (int)(sizeof(drvYUVFormats) / sizeof(drvYUVFormats[0])); j++)
      {
        SDL_PixelFormat to = drvYUVFormats[j];
        int toPitch = to == SDL_PIXELFORMAT_YUY2 || to == SDL_PIXELFORMAT_UYVY || to == SDL_PIXELFORMAT_YVYU ||
                      to == SDL_PIXELFORMAT_P010 ? 36 * 2 : 36;
        memset(other, 0, sizeof(other));
        ok = SDL_ConvertPixelsAndColorspace(36, 22, format, spaces[s], 0, yuv, pitch, to, spaces[s], 0, other, toPitch);
        printf(" %d", ok);
        if (ok)
          printf(":%08x", (unsigned int)(drvHash(DRV_FNV, other, sizeof(other)) >> 32));
      }
      printf("\n");
    }
  SDL_DestroySurface(picture);
}

static void testBlits(void)
{
  static const SDL_PixelFormat sources[] = {SDL_PIXELFORMAT_ARGB8888, SDL_PIXELFORMAT_RGBA8888, SDL_PIXELFORMAT_ABGR8888,
                                            SDL_PIXELFORMAT_BGRA8888, SDL_PIXELFORMAT_XRGB8888, SDL_PIXELFORMAT_RGB565,
                                            SDL_PIXELFORMAT_RGB24, SDL_PIXELFORMAT_BGR24, SDL_PIXELFORMAT_INDEX8,
                                            SDL_PIXELFORMAT_INDEX4MSB, SDL_PIXELFORMAT_INDEX1LSB, SDL_PIXELFORMAT_ARGB4444,
                                            SDL_PIXELFORMAT_ARGB1555, SDL_PIXELFORMAT_ARGB2101010, SDL_PIXELFORMAT_RGBA64,
                                            SDL_PIXELFORMAT_RGBA128_FLOAT};
  static const SDL_PixelFormat targets[] = {SDL_PIXELFORMAT_ARGB8888, SDL_PIXELFORMAT_XRGB8888, SDL_PIXELFORMAT_ABGR8888,
                                            SDL_PIXELFORMAT_RGBA8888, SDL_PIXELFORMAT_RGB565, SDL_PIXELFORMAT_XRGB1555,
                                            SDL_PIXELFORMAT_RGB24, SDL_PIXELFORMAT_ARGB4444, SDL_PIXELFORMAT_INDEX8,
                                            SDL_PIXELFORMAT_XRGB2101010, SDL_PIXELFORMAT_RGBA64_FLOAT};
  static const SDL_BlendMode modes[] = {SDL_BLENDMODE_NONE, SDL_BLENDMODE_BLEND, SDL_BLENDMODE_BLEND_PREMULTIPLIED,
                                        SDL_BLENDMODE_ADD, SDL_BLENDMODE_ADD_PREMULTIPLIED, SDL_BLENDMODE_MOD, SDL_BLENDMODE_MUL};
  static unsigned char memory[64 * 48 * 16];
  int s, t, m, variant;
  drvSection("blits");
  for (s = 0; s < (int)(sizeof(sources) / sizeof(sources[0])); s++)
  {
    SDL_Surface* source = drvPictureAs(37, 23, sources[s]);
    for (t = 0; t < (int)(sizeof(targets) / sizeof(targets[0])); t++)
    {
      unsigned long long hash = DRV_FNV;
      /* (none of fewer bits than a byte into RGBA64_FLOAT or XRGB2101010: SDL_Blit_Slow_Float's ReadFloatPixel reads
         past the source's rows) */
      if (drvSlowFloatOfBits(sources[s], targets[t]))
        continue;
      int pitch = 64 * SDL_BYTESPERPIXEL(targets[t]);
      SDL_Surface* target = SDL_CreateSurfaceFrom(64, 48, targets[t], memory, pitch);
      SDL_Palette* palette = NULL;
      int failures = 0;
      if (!target)
        drvFail("SDL_CreateSurfaceFrom");
      if (SDL_ISPIXELFORMAT_INDEXED(targets[t]))
      {
        palette = drvPalette(256);
        SDL_SetSurfacePalette(target, palette);
      }
      for (m = 0; m < (int)(sizeof(modes) / sizeof(modes[0])); m++)
        for (variant = 0; variant < 16; variant++)
        {
          /* (a source of fewer bits than a byte from its first column, into the target's clip: SDL's BlitBto* read past
             each row when they skip pixels at its start, past the surface's memory in its last row) */
          bool bits = SDL_BITSPERPIXEL(sources[s]) < 8;
          SDL_Rect from = {variant & 1 && !bits ? 3 : 0, variant & 2 ? 2 : 0, 37, 23};
          SDL_Rect to = {(variant * 7) % 40 + (bits ? 2 : -5), (variant * 5) % 30 - 4, 0, 0};
          Uint32 key = SDL_MapSurfaceRGBA(source, 255, 0, 0, 255);
          SDL_Rect clip = {2, 3, 55, 40};
          int k;
          memset(memory, 0, sizeof(memory));
          for (k = 0; k < 64 * 48; k++)
          {
            Uint8 v = (Uint8)(k * 7);
            SDL_WriteSurfacePixel(target, k % 64, k / 64, v, (Uint8)(255 - v), (Uint8)(k / 64 * 5), (Uint8)(k * 3));
          }
          SDL_SetSurfaceBlendMode(source, modes[m]);
          SDL_SetSurfaceAlphaMod(source, variant & 4 ? 128 : 255);
          if (variant & 8)
            SDL_SetSurfaceColorMod(source, 200, 100, 50);
          else
            SDL_SetSurfaceColorMod(source, 255, 255, 255);
          SDL_SetSurfaceColorKey(source, (variant % 3) == 0, key);
          SDL_SetSurfaceRLE(source, (variant % 5) == 1);
          SDL_SetSurfaceClipRect(target, (variant % 4) == 3 ? &clip : NULL);
          if (!SDL_BlitSurface(source, &from, target, &to))
            failures++;
          hash = drvHashValue(hash, to.x * 10000 + to.y * 100 + to.w * 1000000 + to.h);
          hash = drvHash(hash, memory, (size_t)(pitch * 48));
        }
      printf("blit %s -> %s: %016llx%s%s\n", drvFormatName(sources[s]), drvFormatName(targets[t]), hash,
             failures ? " failures: " : "", failures ? drvError() : "");
      SDL_DestroySurface(target);
      SDL_DestroyPalette(palette);
    }
    printf("source %s: RLE %d key %d\n", drvFormatName(sources[s]), SDL_SurfaceHasRLE(source), SDL_SurfaceHasColorKey(source));
    SDL_DestroySurface(source);
  }
}

static void testScaling(void)
{
  static const SDL_PixelFormat formats[] = {SDL_PIXELFORMAT_ARGB8888, SDL_PIXELFORMAT_ABGR8888, SDL_PIXELFORMAT_RGB565,
                                            SDL_PIXELFORMAT_RGB24, SDL_PIXELFORMAT_INDEX8, SDL_PIXELFORMAT_RGBA64_FLOAT,
                                            SDL_PIXELFORMAT_XRGB2101010};
  static const SDL_ScaleMode scales[] = {SDL_SCALEMODE_NEAREST, SDL_SCALEMODE_LINEAR, SDL_SCALEMODE_PIXELART};
  static const SDL_Rect places[] = {{0, 0, 80, 60}, {5, 7, 20, 11}, {-10, -6, 100, 70}, {30, 20, 9, 31}, {1, 1, 37, 23},
                                    {40, 30, 74, 46}, {3, 50, 2, 2}};
  int f, sc, p, k;
  drvSection("scaling, tiling, flips and rotation");
  for (f = 0; f < (int)(sizeof(formats) / sizeof(formats[0])); f++)
  {
    SDL_Surface* source = drvPictureAs(37, 23, formats[f]);
    SDL_Surface* target = drvPictureAs(80, 60, formats[f] == SDL_PIXELFORMAT_INDEX8 ? SDL_PIXELFORMAT_ARGB8888 : formats[f]);
    for (sc = 0; sc < 3; sc++)
    {
      unsigned long long blit = DRV_FNV, stretch = DRV_FNV, tiled = DRV_FNV, grid = DRV_FNV;
      SDL_Surface* scaled;
      SDL_SetSurfaceBlendMode(source, sc == 1 ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE);
      for (p = 0; p < (int)(sizeof(places) / sizeof(places[0])); p++)
      {
        SDL_Rect to = places[p];
        SDL_Rect part = {4, 3, 20 + p, 15};
        bool ok = SDL_BlitSurfaceScaled(source, p & 1 ? &part : NULL, target, &to, scales[sc]);
        blit = drvHashValue(blit, ok);
        blit = drvHashValue(blit, (long long)drvSurfaceHash(target));
        ok = SDL_StretchSurface(source, p & 1 ? &part : NULL, target, &places[p], scales[sc]);
        stretch = drvHashValue(stretch, ok);
        stretch = drvHashValue(stretch, (long long)drvSurfaceHash(target));
        /* (not into the last place, 2 by 2 pixels, smaller than a tile: SDL_StretchSurfaceUncheckedLinear reads a null
           pointer there, from RGB565 and RGB24) */
        ok = p == 6 ? false : SDL_BlitSurfaceTiledWithScale(source, &part, 0.5f + (float)p * 0.375f, scales[sc], target,
                                                            &places[p]);
        tiled = drvHashValue(tiled, ok);
        tiled = drvHashValue(tiled, (long long)drvSurfaceHash(target));
        ok = SDL_BlitSurface9Grid(source, NULL, 5, 6 + p, 4, 3, p == 0 ? 0.0f : (float)p * 0.5f, scales[sc], target, &places[p]);
        grid = drvHashValue(grid, ok);
        grid = drvHashValue(grid, (long long)drvSurfaceHash(target));
      }
      printf("scale %s %d: blit %016llx stretch %016llx tiled %016llx grid %016llx", drvFormatName(formats[f]), (int)scales[sc],
             blit, stretch, tiled, grid);
      printf(" tiled %d", SDL_BlitSurfaceTiled(source, NULL, target, NULL));
      printf(" %016llx", drvSurfaceHash(target));
      scaled = SDL_ScaleSurface(source, 53 + sc, 17 + 13 * sc, scales[sc]);
      printf(" scaled %016llx%s\n", drvSurfaceHash(scaled), scaled ? "" : drvError());
      SDL_DestroySurface(scaled);
    }
    for (k = 0; k < 4; k++)
    {
      SDL_Surface* copy = SDL_DuplicateSurface(source);
      printf("flip %s %d: %d", drvFormatName(formats[f]), k, SDL_FlipSurface(copy, (SDL_FlipMode)k));
      printf(" %016llx\n", drvSurfaceHash(copy));
      SDL_DestroySurface(copy);
    }
    for (k = 0; k < 8; k++)
    {
      static const float angles[] = {0.0f, 90.0f, 180.0f, 270.0f, -90.0f, 30.0f, -45.5f, 721.0f};
      SDL_Surface* rotated = SDL_RotateSurface(source, angles[k]);
      printf("rotate %s %d: %016llx", drvFormatName(formats[f]), k, drvSurfaceHash(rotated));
      if (rotated)
        printf(" %dx%d\n", rotated->w, rotated->h);
      else
        printf(" %s\n", drvError());
      SDL_DestroySurface(rotated);
    }
    SDL_DestroySurface(source);
    SDL_DestroySurface(target);
  }
}

static void testFills(void)
{
  static const SDL_PixelFormat formats[] = {SDL_PIXELFORMAT_INDEX1MSB, SDL_PIXELFORMAT_INDEX4LSB, SDL_PIXELFORMAT_INDEX8,
                                            SDL_PIXELFORMAT_RGB332, SDL_PIXELFORMAT_RGB565, SDL_PIXELFORMAT_RGB24,
                                            SDL_PIXELFORMAT_ARGB8888, SDL_PIXELFORMAT_ABGR2101010, SDL_PIXELFORMAT_RGBA64,
                                            SDL_PIXELFORMAT_RGB96_FLOAT, SDL_PIXELFORMAT_RGBA128_FLOAT};
  int f, k;
  drvSection("fills");
  for (f = 0; f < (int)(sizeof(formats) / sizeof(formats[0])); f++)
  {
    SDL_Surface* surface = SDL_CreateSurface(45, 31, formats[f]);
    SDL_Rect rects[5] = {{0, 0, 10, 10}, {5, 5, 50, 3}, {-3, 20, 8, 20}, {44, 30, 1, 1}, {10, 10, 0, 5}};
    SDL_Rect clip = {3, 2, 30, 20}, got = {0, 0, 0, 0};
    if (!surface)
      drvFail("SDL_CreateSurface");
    if (SDL_ISPIXELFORMAT_INDEXED(formats[f]))
    {
      SDL_Palette* palette = SDL_CreateSurfacePalette(surface);
      printf("palette %d colors\n", palette ? palette->ncolors : -1);
    }
    printf("fill %s:", drvFormatName(formats[f]));
    printf(" %d", SDL_FillSurfaceRect(surface, NULL, SDL_MapSurfaceRGBA(surface, 10, 20, 30, 40)));
    printf(" %016llx", drvSurfaceHash(surface));
    for (k = 0; k < 5; k++)
    {
      printf(" %d",
             SDL_FillSurfaceRect(surface, &rects[k], SDL_MapSurfaceRGB(surface, (Uint8)(50 * k), 255, (Uint8)(255 - 40 * k))));
      printf(" %08x", (unsigned int)(drvSurfaceHash(surface) >> 32));
    }
    printf(" rects %d", SDL_FillSurfaceRects(surface, rects, 5, SDL_MapSurfaceRGB(surface, 1, 2, 3)));
    printf(" %016llx", drvSurfaceHash(surface));
    printf(" clip %d", SDL_SetSurfaceClipRect(surface, &clip));
    SDL_GetSurfaceClipRect(surface, &got);
    printf(" %d,%d %dx%d", got.x, got.y, got.w, got.h);
    printf(" %d", SDL_FillSurfaceRect(surface, NULL, SDL_MapSurfaceRGB(surface, 255, 255, 255)));
    printf(" %016llx", drvSurfaceHash(surface));
    printf(" clear %d", SDL_ClearSurface(surface, 0.25f, 0.5f, 1.5f, 0.75f));
    printf(" %016llx\n", drvSurfaceHash(surface));
    SDL_DestroySurface(surface);
  }
}

static void testImageFiles(void)
{
  static const SDL_PixelFormat formats[] = {SDL_PIXELFORMAT_ARGB8888, SDL_PIXELFORMAT_XRGB8888, SDL_PIXELFORMAT_RGB24,
                                            SDL_PIXELFORMAT_BGR24, SDL_PIXELFORMAT_RGB565, SDL_PIXELFORMAT_ARGB1555,
                                            SDL_PIXELFORMAT_INDEX8, SDL_PIXELFORMAT_INDEX4MSB, SDL_PIXELFORMAT_INDEX1MSB,
                                            SDL_PIXELFORMAT_ABGR8888, SDL_PIXELFORMAT_RGBA64, SDL_PIXELFORMAT_RGBA128_FLOAT};
  int f, kind;
  drvSection("BMP and PNG");
  for (f = 0; f < (int)(sizeof(formats) / sizeof(formats[0])); f++)
    for (kind = 0; kind < 2; kind++)
    {
      SDL_Surface* picture = drvPictureAs(kind ? 29 : 37, kind ? 31 : 23, formats[f]);
      SDL_IOStream* io = SDL_IOFromDynamicMem();
      bool saved = kind ? SDL_SavePNG_IO(picture, io, false) : SDL_SaveBMP_IO(picture, io, false);
      Sint64 size = SDL_GetIOSize(io);
      void* bytes;
      size_t length = 0;
      SDL_Surface* loaded;
      SDL_SeekIO(io, 0, SDL_IO_SEEK_SET);
      bytes = SDL_LoadFile_IO(io, &length, false);
      SDL_SeekIO(io, 0, SDL_IO_SEEK_SET);
      loaded = kind ? SDL_LoadPNG_IO(io, false) : SDL_LoadBMP_IO(io, false);
      printf("%s %s: saved %d size %lld %016llx loaded %s %016llx", kind ? "png" : "bmp", drvFormatName(formats[f]), saved,
             (long long)size, drvHash(DRV_FNV, bytes, length), loaded ? drvFormatName(loaded->format) : drvError(),
             drvSurfaceHash(loaded));
      SDL_DestroySurface(loaded);
      SDL_SeekIO(io, 0, SDL_IO_SEEK_SET);
      loaded = SDL_LoadSurface_IO(io, false);
      printf(" any %016llx\n", drvSurfaceHash(loaded));
      SDL_DestroySurface(loaded);
      if (bytes && length > 60)
      {
        /* damaged: a header byte, then a cut */
        SDL_IOStream* damaged;
        ((unsigned char*)bytes)[kind ? 20 : 14] ^= 0x40;
        damaged = SDL_IOFromConstMem(bytes, length);
        loaded = kind ? SDL_LoadPNG_IO(damaged, true) : SDL_LoadBMP_IO(damaged, true);
        printf("  damaged: %016llx %s", drvSurfaceHash(loaded), loaded ? "" : drvError());
        SDL_DestroySurface(loaded);
        damaged = SDL_IOFromConstMem(bytes, length / 2);
        loaded = kind ? SDL_LoadPNG_IO(damaged, true) : SDL_LoadBMP_IO(damaged, true);
        printf(" cut: %016llx %s\n", drvSurfaceHash(loaded), loaded ? "" : drvError());
        SDL_DestroySurface(loaded);
      }
      SDL_free(bytes);
      SDL_CloseIO(io);
      SDL_DestroySurface(picture);
    }
}

/* ---- audio ---- */

static const SDL_AudioFormat drvAudioFormats[] = {SDL_AUDIO_U8, SDL_AUDIO_S8, SDL_AUDIO_S16LE, SDL_AUDIO_S16BE, SDL_AUDIO_S32LE,
                                                 SDL_AUDIO_S32BE, SDL_AUDIO_F32LE, SDL_AUDIO_F32BE};

/* frames of sines and noise in a format: each channel its own pitch */
static Uint8* drvSound(SDL_AudioFormat format, int channels, int frames, int seed)
{
  int size = SDL_AUDIO_BYTESIZE(format);
  Uint8* data = (Uint8*)SDL_malloc((size_t)(frames * channels * size));
  int f, c;
  for (f = 0; f < frames; f++)
    for (c = 0; c < channels; c++)
    {
      double phase = (double)f * (0.013 + 0.007 * c + 0.001 * seed);
      double value = 0.7 * SDL_sin(phase * 6.283185307179586) + 0.25 * ((double)(drvNext() % 2001) / 1000.0 - 1.0);
      Uint8* at = data + ((size_t)f * (size_t)channels + (size_t)c) * (size_t)size;
      Sint32 integer;
      float single;
      Uint32 bits;
      if (f % 97 == 3)
        value = c & 1 ? -1.25 : 1.25; /* (beyond the range: clipped) */
      switch ((int)format)
      {
      case SDL_AUDIO_U8:
        integer = (Sint32)(value * 127.0) + 128;
        at[0] = (Uint8)(integer < 0 ? 0 : integer > 255 ? 255 : integer);
        break;
      case SDL_AUDIO_S8:
        integer = (Sint32)(value * 127.0);
        at[0] = (Uint8)(Sint8)(integer < -128 ? -128 : integer > 127 ? 127 : integer);
        break;
      case SDL_AUDIO_S16LE:
      case SDL_AUDIO_S16BE:
        integer = (Sint32)(value * 32767.0);
        integer = integer < -32768 ? -32768 : integer > 32767 ? 32767 : integer;
        if (format == SDL_AUDIO_S16LE)
        {
          at[0] = (Uint8)integer;
          at[1] = (Uint8)(integer >> 8);
        }
        else
        {
          at[1] = (Uint8)integer;
          at[0] = (Uint8)(integer >> 8);
        }
        break;
      case SDL_AUDIO_S32LE:
      case SDL_AUDIO_S32BE:
        integer = value >= 1.0 ? 2147483647 : value <= -1.0 ? (Sint32)(-2147483647 - 1) : (Sint32)(value * 2147483647.0);
        bits = (Uint32)integer;
        if (format == SDL_AUDIO_S32BE)
          bits = SDL_Swap32(bits);
        memcpy(at, &bits, 4);
        break;
      default:
        single = (float)value;
        memcpy(&bits, &single, 4);
        if (format == SDL_AUDIO_F32BE)
          bits = SDL_Swap32(bits);
        memcpy(at, &bits, 4);
        break;
      }
    }
  return data;
}

static void testAudioConversion(void)
{
  static const SDL_AudioSpec specs[] = {{SDL_AUDIO_S16LE, 2, 44100}, {SDL_AUDIO_F32LE, 1, 48000}, {SDL_AUDIO_U8, 1, 8000},
                                        {SDL_AUDIO_S32BE, 6, 22050}, {SDL_AUDIO_S8, 3, 11025}, {SDL_AUDIO_F32BE, 8, 96000},
                                        {SDL_AUDIO_S16BE, 4, 32000}, {SDL_AUDIO_S32LE, 2, 44100}, {SDL_AUDIO_F32LE, 5, 7999},
                                        {SDL_AUDIO_S16LE, 7, 384000}};
  int i, k;
  drvSection("audio formats and conversion");
  for (i = 0; i < (int)(sizeof(drvAudioFormats) / sizeof(drvAudioFormats[0])); i++)
    printf("format %04x %s: silence %d bits %d size %d float %d big %d signed %d\n", (unsigned int)drvAudioFormats[i],
           SDL_GetAudioFormatName(drvAudioFormats[i]), SDL_GetSilenceValueForFormat(drvAudioFormats[i]),
           (int)SDL_AUDIO_BITSIZE(drvAudioFormats[i]), (int)SDL_AUDIO_BYTESIZE(drvAudioFormats[i]),
           SDL_AUDIO_ISFLOAT(drvAudioFormats[i]) != 0, SDL_AUDIO_ISBIGENDIAN(drvAudioFormats[i]) != 0,
           SDL_AUDIO_ISSIGNED(drvAudioFormats[i]) != 0);
  printf("format unknown: %s %d\n", SDL_GetAudioFormatName(SDL_AUDIO_UNKNOWN),
         SDL_GetSilenceValueForFormat((SDL_AudioFormat)0x1234));
  for (i = 0; i < (int)(sizeof(specs) / sizeof(specs[0])); i++)
  {
    int frames = 2000 + 37 * i;
    Uint8* sound = drvSound(specs[i].format, specs[i].channels, frames, i);
    int length = frames * specs[i].channels * SDL_AUDIO_BYTESIZE(specs[i].format);
    for (k = 0; k < (int)(sizeof(specs) / sizeof(specs[0])); k++)
    {
      Uint8* out = NULL;
      int outLength = 0;
      bool ok = SDL_ConvertAudioSamples(&specs[i], sound, length, &specs[k], &out, &outLength);
      printf("convert %d -> %d: %d %d %016llx\n", i, k, ok, outLength, drvHash(DRV_FNV, out, (size_t)(ok ? outLength : 0)));
      SDL_free(out);
    }
    SDL_free(sound);
  }
  {
    SDL_AudioSpec bad = {SDL_AUDIO_S16LE, 0, 44100}, good = {SDL_AUDIO_S16LE, 2, 44100};
    Uint8 data[8] = {0};
    Uint8* out = NULL;
    int outLength = 0;
    printf("convert bad channels %d", SDL_ConvertAudioSamples(&bad, data, 8, &good, &out, &outLength));
    printf(": %s", drvError());
    bad.channels = 2;
    bad.freq = 0;
    printf(" bad rate %d", SDL_ConvertAudioSamples(&bad, data, 8, &good, &out, &outLength));
    printf(": %s", drvError());
    printf(" odd length %d", SDL_ConvertAudioSamples(&good, data, 7, &good, &out, &outLength));
    printf(": %s\n", drvError());
  }
}

static void SDLCALL drvStreamCallback(void* userdata, SDL_AudioStream* stream, int additional, int total)
{
  (void)stream;
  printf("  %s callback %d %d\n", (const char*)userdata, additional, total);
}

static void SDLCALL drvDataComplete(void* userdata, const void* buf, int buflen)
{
  (void)buf;
  printf("  no copy data complete %s %d\n", (const char*)userdata, buflen);
}

static void drvDrain(SDL_AudioStream* stream, int piece, unsigned long long* hash, int* total)
{
  Uint8 buffer[4096];
  int got;
  while ((got = SDL_GetAudioStreamData(stream, buffer, piece)) > 0)
  {
    *hash = drvHash(*hash, buffer, (size_t)got);
    *total += got;
  }
}

static void testAudioStreams(void)
{
  SDL_AudioSpec in = {SDL_AUDIO_S16LE, 2, 44100}, out = {SDL_AUDIO_F32LE, 2, 48000}, gotIn, gotOut;
  SDL_AudioStream* stream = SDL_CreateAudioStream(&in, &out);
  Uint8* sound = drvSound(SDL_AUDIO_S16LE, 2, 6000, 3);
  int at = 0, step = 0, total = 0, count = 0, i;
  int* map;
  unsigned long long hash = DRV_FNV;
  drvSection("audio streams");
  if (!stream)
    drvFail("SDL_CreateAudioStream");
  SDL_GetAudioStreamFormat(stream, &gotIn, &gotOut);
  printf("formats %04x %d %d -> %04x %d %d properties %d\n", (unsigned int)gotIn.format, gotIn.channels, gotIn.freq,
         (unsigned int)gotOut.format, gotOut.channels, gotOut.freq, SDL_GetAudioStreamProperties(stream) != 0);
  SDL_SetAudioStreamPutCallback(stream, drvStreamCallback, (void*)"put");
  while (at < 6000 * 4)
  {
    int piece = 4 * (37 + 113 * (step % 7));
    if (piece > 6000 * 4 - at)
      piece = 6000 * 4 - at;
    SDL_PutAudioStreamData(stream, sound + at, piece);
    at += piece;
    printf("step %d: put %d available %d queued %d", step, piece, SDL_GetAudioStreamAvailable(stream),
           SDL_GetAudioStreamQueued(stream));
    if (step == 3)
      printf(" gain %d", SDL_SetAudioStreamGain(stream, 0.5f));
    if (step == 5)
      printf(" ratio %d", SDL_SetAudioStreamFrequencyRatio(stream, 1.7f));
    if (step == 7)
    {
      static const int swap[2] = {1, 0};
      printf(" input map %d", SDL_SetAudioStreamInputChannelMap(stream, swap, 2));
    }
    if (step == 9)
      printf(" ratio %d", SDL_SetAudioStreamFrequencyRatio(stream, 0.37f));
    if (step == 11)
    {
      SDL_AudioSpec mono = {SDL_AUDIO_S8, 1, 22050};
      printf(" output format %d", SDL_SetAudioStreamFormat(stream, NULL, &mono));
    }
    printf(" gain %08x ratio %08x\n", drvFloatBits(SDL_GetAudioStreamGain(stream)),
           drvFloatBits(SDL_GetAudioStreamFrequencyRatio(stream)));
    if (step % 3 == 2)
      drvDrain(stream, 4 * (1 + step * 29), &hash, &total);
    step++;
  }
  SDL_SetAudioStreamPutCallback(stream, NULL, NULL);
  SDL_SetAudioStreamGetCallback(stream, drvStreamCallback, (void*)"get");
  printf("flush %d", SDL_FlushAudioStream(stream));
  printf(" available %d\n", SDL_GetAudioStreamAvailable(stream));
  drvDrain(stream, 1000, &hash, &total);
  printf("drained %d %016llx available %d\n", total, hash, SDL_GetAudioStreamAvailable(stream));
  map = SDL_GetAudioStreamInputChannelMap(stream, &count);
  printf("input map %d:", count);
  for (i = 0; map && i < count; i++)
    printf(" %d", map[i]);
  printf("\n");
  SDL_free(map);
  SDL_SetAudioStreamGetCallback(stream, NULL, NULL);
  /* (the channel map set again as none before the stream's destroy, which leaks it: SDL 3.4.18 frees a stream's
     channel map where it is set again or its side's channels change, not in SDL_DestroyAudioStream) */
  SDL_SetAudioStreamInputChannelMap(stream, NULL, 2);
  SDL_DestroyAudioStream(stream);
  SDL_free(sound);
  /* planar data, no copy data and an output channel map, 6 channels down to 2 */
  {
    SDL_AudioSpec six = {SDL_AUDIO_F32LE, 6, 48000}, two = {SDL_AUDIO_S16LE, 2, 44100};
    static float planes[6][1000];
    const void* channels[6];
    static const int outputMap[2] = {1, 0};
    int c, f;
    Uint8* block = drvSound(SDL_AUDIO_F32LE, 6, 500, 9);
    stream = SDL_CreateAudioStream(&six, &two);
    for (c = 0; c < 6; c++)
    {
      for (f = 0; f < 1000; f++)
        planes[c][f] = (float)SDL_sin((double)f * 0.01 * (c + 1));
      channels[c] = planes[c];
    }
    hash = DRV_FNV;
    total = 0;
    printf("planar %d", SDL_PutAudioStreamPlanarData(stream, channels, 6, 1000));
    printf(" no copy %d", SDL_PutAudioStreamDataNoCopy(stream, block, 500 * 6 * 4, drvDataComplete, (void*)"block"));
    printf(" output map %d", SDL_SetAudioStreamOutputChannelMap(stream, outputMap, 2));
    /* (a gain of float input, which SDL scales into another buffer) */
    printf(" gain %d", SDL_SetAudioStreamGain(stream, 0.75f));
    printf(" null planes %d\n", SDL_PutAudioStreamPlanarData(stream, NULL, 6, 10));
    SDL_FlushAudioStream(stream);
    drvDrain(stream, 333, &hash, &total);
    printf("planar drained %d %016llx\n", total, hash);
    printf("clear %d", SDL_ClearAudioStream(stream));
    printf(" available %d\n", SDL_GetAudioStreamAvailable(stream));
    SDL_SetAudioStreamOutputChannelMap(stream, NULL, 2);
    SDL_DestroyAudioStream(stream);
    SDL_free(block);
  }
}

static void testMixAudio(void)
{
  static const float volumes[] = {0.0f, 0.25f, 1.0f, 1.5f};
  Uint8 a[2048], b[2048];
  int i, v;
  drvSection("SDL_MixAudio");
  for (i = 0; i < (int)(sizeof(drvAudioFormats) / sizeof(drvAudioFormats[0])); i++)
  {
    Uint8* sound = drvSound(drvAudioFormats[i], 2, 256, i);
    Uint8* other = drvSound(drvAudioFormats[i], 2, 256, i + 5);
    int length = 256 * 2 * SDL_AUDIO_BYTESIZE(drvAudioFormats[i]);
    printf("mix %s:", SDL_GetAudioFormatName(drvAudioFormats[i]));
    for (v = 0; v < 4; v++)
    {
      memcpy(a, sound, (size_t)length);
      memcpy(b, other, (size_t)length);
      printf(" %d", SDL_MixAudio(a, b, drvAudioFormats[i], (Uint32)length, volumes[v]));
      printf(":%016llx", drvHash(DRV_FNV, a, (size_t)length));
    }
    printf("\n");
    SDL_free(sound);
    SDL_free(other);
  }
}

/* A WAV file: its fmt chunk's fields, the extra bytes after them, then a fact chunk when asked, and the data. */
typedef struct
{
  Uint8 bytes[70000];
  int size;
} DrvWave;

static void drvPut16(DrvWave* wave, int value)
{
  wave->bytes[wave->size++] = (Uint8)value;
  wave->bytes[wave->size++] = (Uint8)(value >> 8);
}

static void drvPut32(DrvWave* wave, Uint32 value)
{
  drvPut16(wave, (int)(value & 0xFFFF));
  drvPut16(wave, (int)(value >> 16));
}

static void drvPutTag(DrvWave* wave, const char* tag)
{
  memcpy(wave->bytes + wave->size, tag, 4);
  wave->size += 4;
}

static void drvWave(DrvWave* wave, int tag, int channels, int rate, int blockAlign, int bits, const Uint8* extra, int extraSize,
                    int factFrames, const Uint8* data, int dataSize)
{
  wave->size = 0;
  drvPutTag(wave, "RIFF");
  drvPut32(wave, 0);
  drvPutTag(wave, "WAVE");
  drvPutTag(wave, "fmt ");
  drvPut32(wave, (Uint32)(16 + (extraSize >= 0 ? 2 + extraSize : 0)));
  drvPut16(wave, tag);
  drvPut16(wave, channels);
  drvPut32(wave, (Uint32)rate);
  drvPut32(wave, (Uint32)(rate * blockAlign));
  drvPut16(wave, blockAlign);
  drvPut16(wave, bits);
  if (extraSize >= 0)
  {
    drvPut16(wave, extraSize);
    memcpy(wave->bytes + wave->size, extra, (size_t)extraSize);
    wave->size += extraSize;
  }
  if (factFrames >= 0)
  {
    drvPutTag(wave, "fact");
    drvPut32(wave, 4);
    drvPut32(wave, (Uint32)factFrames);
  }
  drvPutTag(wave, "LIST");
  drvPut32(wave, 10);
  memcpy(wave->bytes + wave->size, "INFOabcdef", 10);
  wave->size += 10;
  drvPutTag(wave, "data");
  drvPut32(wave, (Uint32)dataSize);
  memcpy(wave->bytes + wave->size, data, (size_t)dataSize);
  wave->size += dataSize;
  if (dataSize & 1)
    wave->bytes[wave->size++] = 0;
  wave->bytes[4] = (Uint8)(wave->size - 8);
  wave->bytes[5] = (Uint8)((wave->size - 8) >> 8);
  wave->bytes[6] = (Uint8)((wave->size - 8) >> 16);
  wave->bytes[7] = 0;
}

static void drvLoadWave(const DrvWave* wave, const char* label)
{
  SDL_AudioSpec spec = {SDL_AUDIO_UNKNOWN, 0, 0};
  Uint8* buffer = NULL;
  Uint32 length = 0;
  bool ok = SDL_LoadWAV_IO(SDL_IOFromConstMem(wave->bytes, (size_t)wave->size), true, &spec, &buffer, &length);
  printf("wav %s: %d", label, ok);
  if (ok)
    printf(" %04x %d %d %u %016llx\n", (unsigned int)spec.format, spec.channels, spec.freq, (unsigned int)length,
           drvHash(DRV_FNV, buffer, length));
  else
    printf(" %s\n", drvError());
  SDL_free(buffer);
}

static void testWaves(void)
{
  static DrvWave wave;
  static Uint8 data[60000];
  static const Uint8 floatGuid[16] = {3, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71};
  static const Uint8 pcmGuid[16] = {1, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71};
  static const int coefficients[7][2] = {{256, 0}, {512, -256}, {0, 0}, {192, 64}, {240, 0}, {460, -208}, {392, -232}};
  Uint8 extra[64];
  int channels, bits, i, k;
  char label[64];
  drvSection("WAV files");
  for (channels = 1; channels <= 3; channels++)
    for (bits = 8; bits <= 32; bits += 8)
    {
      int frames = 300 + 7 * bits;
      drvRandomBytes(data, (size_t)(frames * channels * bits / 8));
      drvWave(&wave, 1, channels, 22050 + bits, channels * bits / 8, bits, NULL, -1, -1, data, frames * channels * bits / 8);
      SDL_snprintf(label, sizeof(label), "pcm %d channels %d bits", channels, bits);
      drvLoadWave(&wave, label);
    }
  for (channels = 1; channels <= 2; channels++)
  {
    float floats[800];
    double doubles[400];
    for (i = 0; i < 800; i++)
      floats[i] = (float)SDL_sin(i * 0.05) * (i % 50 == 0 ? 3.0f : 0.9f);
    for (i = 0; i < 400; i++)
      doubles[i] = SDL_cos(i * 0.03) * 0.8;
    drvWave(&wave, 3, channels, 44100, 4 * channels, 32, NULL, 0, 800 / channels, (const Uint8*)floats, sizeof(floats));
    drvLoadWave(&wave, channels == 1 ? "float 32 mono" : "float 32 stereo");
    drvWave(&wave, 3, channels, 44100, 8 * channels, 64, NULL, 0, 400 / channels, (const Uint8*)doubles, sizeof(doubles));
    drvLoadWave(&wave, channels == 1 ? "float 64 mono" : "float 64 stereo");
    drvRandomBytes(data, 1000);
    drvWave(&wave, 6, channels, 8000, channels, 8, NULL, 0, 1000 / channels, data, 1000);
    drvLoadWave(&wave, channels == 1 ? "a-law mono" : "a-law stereo");
    drvWave(&wave, 7, channels, 8000, channels, 8, NULL, 0, 1000 / channels, data, 1000);
    drvLoadWave(&wave, channels == 1 ? "mu-law mono" : "mu-law stereo");
  }
  /* WAVE_FORMAT_EXTENSIBLE: 16-bit PCM of 4 channels and 32-bit floats of 2, a channel mask each */
  for (k = 0; k < 2; k++)
  {
    int sampleBits = k ? 32 : 16, chans = k ? 2 : 4;
    memset(extra, 0, sizeof(extra));
    extra[0] = (Uint8)sampleBits;
    extra[2] = k ? 0x03 : 0x33;
    memcpy(extra + 6, k ? floatGuid : pcmGuid, 16);
    drvRandomBytes(data, 4000);
    if (k)
      for (i = 0; i < 1000; i++)
      {
        float value = (float)SDL_sin(i * 0.07);
        memcpy(data + 4 * i, &value, 4);
      }
    drvWave(&wave, 0xFFFE, chans, 32000, chans * sampleBits / 8, sampleBits, extra, 22, -1, data, 4000);
    drvLoadWave(&wave, k ? "extensible float" : "extensible pcm");
  }
  /* MS ADPCM: blocks of 256 bytes a channel, each with its predictor, delta and two samples */
  for (channels = 1; channels <= 2; channels++)
  {
    int blockAlign = 256 * channels, samplesPerBlock = (blockAlign - 7 * channels) * 8 / (4 * channels) + 2, blocks = 5;
    memset(extra, 0, sizeof(extra));
    extra[0] = (Uint8)samplesPerBlock;
    extra[1] = (Uint8)(samplesPerBlock >> 8);
    extra[2] = 7;
    for (i = 0; i < 7; i++)
    {
      extra[4 + 4 * i] = (Uint8)coefficients[i][0];
      extra[5 + 4 * i] = (Uint8)(coefficients[i][0] >> 8);
      extra[6 + 4 * i] = (Uint8)coefficients[i][1];
      extra[7 + 4 * i] = (Uint8)(coefficients[i][1] >> 8);
    }
    drvRandomBytes(data, (size_t)(blockAlign * blocks));
    for (k = 0; k < blocks; k++)
    {
      Uint8* block = data + k * blockAlign;
      int c;
      for (c = 0; c < channels; c++)
      {
        block[c] = (Uint8)(drvBelow(7));
        block[channels + 2 * c + 1] = (Uint8)(drvBelow(4));
      }
    }
    drvWave(&wave, 2, channels, 22050, blockAlign, 4, extra, 32, samplesPerBlock * blocks - 17, data, blockAlign * blocks);
    drvLoadWave(&wave, channels == 1 ? "ms adpcm mono" : "ms adpcm stereo");
    drvWave(&wave, 2, channels, 22050, blockAlign, 4, extra, 32, -1, data, blockAlign * blocks - 100);
    drvLoadWave(&wave, channels == 1 ? "ms adpcm mono, last block cut" : "ms adpcm stereo, last block cut");
  }
  /* IMA ADPCM: blocks of 256 bytes a channel, each with its sample and step index */
  for (channels = 1; channels <= 2; channels++)
  {
    int blockAlign = 256 * channels, samplesPerBlock = (blockAlign - 4 * channels) * 8 / (4 * channels) + 1, blocks = 4;
    memset(extra, 0, sizeof(extra));
    extra[0] = (Uint8)samplesPerBlock;
    extra[1] = (Uint8)(samplesPerBlock >> 8);
    drvRandomBytes(data, (size_t)(blockAlign * blocks));
    for (k = 0; k < blocks; k++)
    {
      Uint8* block = data + k * blockAlign;
      int c;
      for (c = 0; c < channels; c++)
      {
        block[4 * c + 2] = (Uint8)drvBelow(89);
        block[4 * c + 3] = 0;
      }
    }
    drvWave(&wave, 0x11, channels, 11025, blockAlign, 4, extra, 2, samplesPerBlock * blocks, data, blockAlign * blocks);
    drvLoadWave(&wave, channels == 1 ? "ima adpcm mono" : "ima adpcm stereo");
  }
  /* damaged files */
  drvRandomBytes(data, 400);
  drvWave(&wave, 1, 2, 44100, 4, 16, NULL, -1, -1, data, 400);
  wave.bytes[8] = 'X';
  drvLoadWave(&wave, "not WAVE");
  drvWave(&wave, 1, 0, 44100, 4, 16, NULL, -1, -1, data, 400);
  drvLoadWave(&wave, "no channels");
  drvWave(&wave, 0x55, 2, 44100, 4, 16, NULL, -1, -1, data, 400);
  drvLoadWave(&wave, "mp3 tag");
  drvWave(&wave, 1, 2, 44100, 4, 16, NULL, -1, -1, data, 400);
  wave.size -= 150;
  drvLoadWave(&wave, "truncated data");
  drvWave(&wave, 1, 2, 44100, 4, 12, NULL, -1, -1, data, 400);
  drvLoadWave(&wave, "12 bits");
  drvWave(&wave, 0x11, 1, 11025, 256, 4, extra, 2, -1, data, 300);
  wave.bytes[wave.size - 300 + 2] = 200;
  drvLoadWave(&wave, "ima step index 200");
}

static void testAudioDevices(void)
{
  int count = 0, i, frames = 0;
  SDL_AudioDeviceID* devices;
  SDL_AudioSpec spec = {SDL_AUDIO_UNKNOWN, 0, 0}, want = {SDL_AUDIO_S16LE, 2, 44100};
  SDL_AudioStream* stream;
  drvSection("audio devices (the dummy driver)");
  printf("init %d", SDL_InitSubSystem(SDL_INIT_AUDIO));
  printf(" driver %s\n", drvText(SDL_GetCurrentAudioDriver()));
  devices = SDL_GetAudioPlaybackDevices(&count);
  for (i = 0; i < count; i++)
  {
    printf("playback %d [%s] physical %d playback %d", i, drvText(SDL_GetAudioDeviceName(devices[i])),
           SDL_IsAudioDevicePhysical(devices[i]), SDL_IsAudioDevicePlayback(devices[i]));
    printf(" format %d", SDL_GetAudioDeviceFormat(devices[i], &spec, &frames));
    printf(" %04x %d %d %d\n", (unsigned int)spec.format, spec.channels, spec.freq, frames);
  }
  SDL_free(devices);
  devices = SDL_GetAudioRecordingDevices(&count);
  printf("recording devices %d\n", count);
  SDL_free(devices);
  stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &want, NULL, NULL);
  printf("stream %d paused %d", stream != NULL, SDL_AudioStreamDevicePaused(stream));
  printf(" device gain %08x", drvFloatBits(SDL_GetAudioDeviceGain(SDL_GetAudioStreamDevice(stream))));
  printf(" logical %d physical %d\n", SDL_GetAudioStreamDevice(stream) != 0,
         SDL_IsAudioDevicePhysical(SDL_GetAudioStreamDevice(stream)));
  SDL_DestroyAudioStream(stream);
  {
    /* (a device opened for more than SDL's minimum keeps it, and a spec of nothing takes the hints') */
    static const SDL_AudioSpec specs[3] = {{SDL_AUDIO_F32LE, 6, 96000}, {SDL_AUDIO_UNKNOWN, 0, 0}, {SDL_AUDIO_S16LE, 1, 22050}};
    SDL_SetHint(SDL_HINT_AUDIO_FREQUENCY, "88200");
    SDL_SetHint(SDL_HINT_AUDIO_CHANNELS, "4");
    SDL_SetHint(SDL_HINT_AUDIO_FORMAT, "S32");
    for (i = 0; i < 3; i++)
    {
      SDL_AudioDeviceID device = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &specs[i]);
      printf("open %d", device != 0);
      printf(" format %d", SDL_GetAudioDeviceFormat(device, &spec, &frames));
      printf(" %04x %d %d %d\n", (unsigned int)spec.format, spec.channels, spec.freq, frames);
      SDL_CloseAudioDevice(device);
    }
    SDL_ResetHint(SDL_HINT_AUDIO_FREQUENCY);
    SDL_ResetHint(SDL_HINT_AUDIO_CHANNELS);
    SDL_ResetHint(SDL_HINT_AUDIO_FORMAT);
  }
  SDL_QuitSubSystem(SDL_INIT_AUDIO);
  printf("quit: %d\n", SDL_WasInit(SDL_INIT_AUDIO) != 0);
}

/* ---- events ---- */

static const char* const drvEventTexts[4] =
{
  "", "text", "\xc3\xa9t\xc3\xa9 \xe2\x82\xac 5",
  "a text longer than an event's description keeps: SDL cuts the details at 128 bytes, here"
};

/* An event of a type, its fields from the generator: each 4 bytes a float of a few digits (SDL prints them with its own
   %f and %g, which take the double to an integer: a NaN or a value past 2^64 there is undefined), its bools 0 or 1,
   its enumerations their values and its texts strings. */
static void drvFillEvent(SDL_Event* event, Uint32 type)
{
  float values[sizeof(SDL_Event) / 4];
  size_t i;
  for (i = 0; i < sizeof(values) / sizeof(values[0]); i++)
    values[i] = (float)drvBetween(-1000000, 1000000) / 64.0f;
  memcpy(event, values, sizeof(values));
  event->type = type;
  event->common.timestamp = (Uint64)type * 1000003u;
  switch (type)
  {
  case SDL_EVENT_KEY_DOWN:
  case SDL_EVENT_KEY_UP:
    event->key.down = type == SDL_EVENT_KEY_DOWN;
    event->key.repeat = drvBelow(2) != 0;
    break;
  case SDL_EVENT_TEXT_EDITING:
    event->edit.text = drvEventTexts[drvBelow(4)];
    break;
  case SDL_EVENT_TEXT_EDITING_CANDIDATES:
    event->edit_candidates.candidates = NULL;
    event->edit_candidates.horizontal = drvBelow(2) != 0;
    break;
  case SDL_EVENT_TEXT_INPUT:
    event->text.text = drvEventTexts[drvBelow(4)];
    break;
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
  case SDL_EVENT_MOUSE_BUTTON_UP:
    event->button.down = type == SDL_EVENT_MOUSE_BUTTON_DOWN;
    break;
  case SDL_EVENT_MOUSE_WHEEL:
    event->wheel.direction = drvBelow(2) ? SDL_MOUSEWHEEL_FLIPPED : SDL_MOUSEWHEEL_NORMAL;
    break;
  case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
  case SDL_EVENT_JOYSTICK_BUTTON_UP:
    event->jbutton.down = type == SDL_EVENT_JOYSTICK_BUTTON_DOWN;
    break;
  case SDL_EVENT_JOYSTICK_BATTERY_UPDATED:
    event->jbattery.state = (SDL_PowerState)drvBetween(SDL_POWERSTATE_ERROR, SDL_POWERSTATE_CHARGED);
    break;
  case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
  case SDL_EVENT_GAMEPAD_BUTTON_UP:
    event->gbutton.down = type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    break;
  case SDL_EVENT_CLIPBOARD_UPDATE:
    event->clipboard.owner = drvBelow(2) != 0;
    event->clipboard.num_mime_types = 0;
    event->clipboard.mime_types = NULL;
    break;
  case SDL_EVENT_DROP_FILE:
  case SDL_EVENT_DROP_TEXT:
  case SDL_EVENT_DROP_BEGIN:
  case SDL_EVENT_DROP_COMPLETE:
  case SDL_EVENT_DROP_POSITION:
    event->drop.source = drvEventTexts[drvBelow(4)];
    event->drop.data = drvEventTexts[drvBelow(4)];
    break;
  case SDL_EVENT_AUDIO_DEVICE_ADDED:
  case SDL_EVENT_AUDIO_DEVICE_REMOVED:
  case SDL_EVENT_AUDIO_DEVICE_FORMAT_CHANGED:
    event->adevice.recording = drvBelow(2) != 0;
    break;
  case SDL_EVENT_PEN_DOWN:
  case SDL_EVENT_PEN_UP:
    event->ptouch.eraser = drvBelow(2) != 0;
    event->ptouch.down = type == SDL_EVENT_PEN_DOWN;
    break;
  case SDL_EVENT_PEN_BUTTON_DOWN:
  case SDL_EVENT_PEN_BUTTON_UP:
    event->pbutton.down = type == SDL_EVENT_PEN_BUTTON_DOWN;
    break;
  case SDL_EVENT_PEN_AXIS:
    event->paxis.axis = (SDL_PenAxis)drvBelow(SDL_PEN_AXIS_COUNT + 1); /* (one past the names: [UNKNOWN]) */
    break;
  default:
    break;
  }
}

static void testEventDescriptions(void)
{
  static const Uint32 extra[] = {0x4000, 0x4001, 0x4002, 0x4003, 0x4004, 0x7F00, 0x8000, 0x8001, 0xFFFF, 0x10000, 0xFFFFFFFFu};
  unsigned long long hash = DRV_FNV;
  int unknown = 0, total = 0;
  Uint32 i;
  SDL_Event event;
  char text[200];
  drvSection("event descriptions (each type's, SDL_GetEventDescription)");
  for (i = 0; i < 0x2100 + sizeof(extra) / sizeof(extra[0]); i++)
  {
    int length;
    drvFillEvent(&event, i < 0x2100 ? i : extra[i - 0x2100]);
    length = SDL_GetEventDescription(&event, text, sizeof(text));
    total += length;
    if (strncmp(text, "UNKNOWN", 7) == 0)
    {
      unknown++;
      hash = drvHashText(hash, text);
      continue;
    }
    printf("%d %s\n", length, text);
  }
  printf("unknown %d %016llx, all %d bytes\n", unknown, hash, total);
  printf("null %d [%s]", SDL_GetEventDescription(NULL, text, sizeof(text)), text);
  drvFillEvent(&event, SDL_EVENT_KEY_DOWN);
  printf(" length only %d", SDL_GetEventDescription(&event, NULL, 0));
  printf(" cut %d [%s]\n", SDL_GetEventDescription(&event, text, 12), text);
}

static bool SDLCALL drvDropOdd(void* userdata, SDL_Event* event)
{
  int* calls = (int*)userdata;
  ++*calls;
  if (event->type < SDL_EVENT_USER)
    return true;
  if (event->user.code % 2 != 0)
    return false;
  event->user.code += 100;
  return true;
}

static bool SDLCALL drvWatchEvents(void* userdata, SDL_Event* event)
{
  unsigned long long* hash = (unsigned long long*)userdata;
  *hash = drvHashValue(*hash, event->type);
  if (event->type >= SDL_EVENT_USER)
    *hash = drvHashValue(*hash, event->user.code);
  return true;
}

static bool SDLCALL drvKeepBelow(void* userdata, SDL_Event* event)
{
  return event->type < SDL_EVENT_USER || event->user.code < *(const int*)userdata;
}

static bool drvPushUser(Uint32 type, int code)
{
  SDL_Event event;
  SDL_zero(event);
  event.type = type;
  event.user.timestamp = 1000 + (Uint64)code;
  event.user.windowID = 7;
  event.user.code = code;
  event.user.data1 = (void*)(uintptr_t)(code * 3);
  return SDL_PushEvent(&event);
}

/* Each event the queue holds, taken in order: a user event's code, time and data, SDL's own described (its time zero,
   which is the clock's) */
static void drvDrainEvents(const char* what)
{
  SDL_Event event;
  char text[200];
  int count = 0;
  bool described = false;
  printf("%s:", what);
  while (SDL_PollEvent(&event))
  {
    count++;
    if (event.type >= SDL_EVENT_USER && event.type <= SDL_EVENT_LAST)
    {
      printf("%s %x/%d/%d/%d/%d", described ? "\n " : "", event.type, event.user.code, (int)event.user.timestamp,
             (int)event.user.windowID, (int)(uintptr_t)event.user.data1);
      described = false;
      continue;
    }
    event.common.timestamp = 0;
    SDL_GetEventDescription(&event, text, sizeof(text));
    printf("\n  %s", text);
    described = true;
  }
  printf("%s(%d)\n", described ? "\n  " : " ", count);
}

static void drvPrintCodes(const char* what, const SDL_Event* events, int count)
{
  int i;
  printf("%s %d:", what, count);
  for (i = 0; i < count; i++)
    printf(" %x/%d", events[i].type, events[i].type >= SDL_EVENT_USER ? events[i].user.code : -1);
  printf("\n");
}

static void testEventQueue(void)
{
  SDL_Event events[8];
  SDL_EventFilter filter = NULL;
  void* userdata = NULL;
  unsigned long long hash = DRV_FNV;
  Uint32 base, more;
  int calls = 0, below = 3, i, n, pushed = 0;
  drvSection("event queue: push, peep, poll, filters and watches");
  printf("init %d\n", SDL_InitSubSystem(SDL_INIT_EVENTS));
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
  base = SDL_RegisterEvents(4);
  more = SDL_RegisterEvents(2);
  printf("registered %x %x", base, more);
  printf(" none %x", SDL_RegisterEvents(0));
  printf(" too many %x\n", SDL_RegisterEvents(100000));
  for (i = 0; i < 6; i++)
    pushed += drvPushUser(base + (Uint32)(i % 3), i);
  printf("pushed %d has %d %d %d", pushed, SDL_HasEvent(base), SDL_HasEvent(base + 3), SDL_HasEvent(SDL_EVENT_QUIT));
  printf(" range %d %d\n", SDL_HasEvents(base, base + 1), SDL_HasEvents(more, more + 1));
  n = SDL_PeepEvents(events, 8, SDL_PEEKEVENT, base + 1, base + 2);
  drvPrintCodes("peek", events, n);
  n = SDL_PeepEvents(events, 1, SDL_GETEVENT, base + 2, base + 2);
  drvPrintCodes("get one", events, n);
  printf("count %d\n", SDL_PeepEvents(NULL, 0, SDL_PEEKEVENT, base, base + 5));
  SDL_zeroa(events);
  events[0].type = SDL_EVENT_QUIT;
  events[0].quit.timestamp = 5;
  for (i = 1; i < 3; i++)
  {
    events[i].type = more + (Uint32)i - 1;
    events[i].user.timestamp = 50 + (Uint64)i;
    events[i].user.code = 40 + i;
  }
  printf("added %d\n", SDL_PeepEvents(events, 3, SDL_ADDEVENT, 0, 0));
  drvDrainEvents("queue");
  SDL_SetEventFilter(drvDropOdd, &calls);
  pushed = 0;
  for (i = 0; i < 6; i++)
    pushed += drvPushUser(base, i);
  printf("filter: pushed %d of 6, calls %d", pushed, calls);
  printf(" get %d", SDL_GetEventFilter(&filter, &userdata));
  printf(" ours %d %d\n", filter == drvDropOdd, userdata == &calls);
  drvDrainEvents("filtered");
  SDL_SetEventFilter(NULL, NULL);
  printf("no filter %d %d\n", SDL_GetEventFilter(&filter, &userdata), filter == NULL);
  printf("watch %d", SDL_AddEventWatch(drvWatchEvents, &hash));
  for (i = 0; i < 4; i++)
    drvPushUser(more, 10 + i);
  SDL_RemoveEventWatch(drvWatchEvents, &hash);
  drvPushUser(more, 20);
  printf(" hash %016llx\n", hash);
  SDL_FilterEvents(drvKeepBelow, &below);
  for (i = 0; i < 5; i++)
    drvPushUser(base + 1, i);
  SDL_FilterEvents(drvKeepBelow, &below);
  drvDrainEvents("kept below 3");
  SDL_SetEventEnabled(base + 3, false);
  printf("disabled: enabled %d", SDL_EventEnabled(base + 3));
  printf(" push %d", drvPushUser(base + 3, 1));
  printf(" has %d", SDL_HasEvent(base + 3));
  SDL_SetEventEnabled(base + 3, true);
  printf(" enabled again %d\n", SDL_EventEnabled(base + 3));
  for (i = 0; i < 8; i++)
    drvPushUser(base + (Uint32)(i % 4), i);
  SDL_FlushEvent(base + 1);
  SDL_FlushEvents(base + 2, base + 3);
  drvDrainEvents("flushed");
  pushed = 0;
  for (i = 0; i < 65600; i++)
    pushed += drvPushUser(base, i);
  printf("full: pushed %d [%s]", pushed, drvError());
  n = SDL_PeepEvents(events, 8, SDL_GETEVENT, base, base);
  printf(" first %d %d", n, events[0].user.code);
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
  printf(" flushed %d\n", SDL_HasEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST));
  SDL_ClearError();
  printf("wait empty %d", SDL_WaitEventTimeout(&events[0], 0));
  drvPushUser(more + 1, 77);
  printf(" wait %d", SDL_WaitEventTimeout(&events[0], 10));
  printf(" %x %d\n", events[0].type, events[0].user.code);
  SDL_QuitSubSystem(SDL_INIT_EVENTS);
  printf("quit: peep %d", SDL_PeepEvents(events, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST));
  printf(" [%s]\n", drvError());
  SDL_ClearError();
}

/* ---- the keyboard's names and its keymap with no window (SDL's default one) ---- */

static void testKeyboardNames(void)
{
  static const SDL_Keycode keys[] = {SDLK_A, SDLK_Z, SDLK_SPACE, SDLK_RETURN, SDLK_ESCAPE, SDLK_KP_7, SDLK_F12, SDLK_LSHIFT,
                                     SDLK_RGUI, 0xE9, 0x20AC, 0x1F600, SDLK_EXTENDED_MASK | 1, SDLK_SCANCODE_MASK | 300, 0x7F,
                                     0x2F, 0};
  static const char* const names[] = {"A", "a", "Space", "space", "Keypad 7", "Left Shift", "F12", "\xc3\xa9", "\xc3\x89",
                                      "\xe2\x82\xac", "Return", "Enter", "Escape", "Backspace", "Delete", "Unknown name", "",
                                      "0x41"};
  static const SDL_Keymod mods[] = {SDL_KMOD_NONE, SDL_KMOD_SHIFT, SDL_KMOD_CAPS, SDL_KMOD_NUM, SDL_KMOD_MODE,
                                    SDL_KMOD_LSHIFT | SDL_KMOD_CAPS};
  static const SDL_Scancode scancodes[] = {SDL_SCANCODE_A, SDL_SCANCODE_1, SDL_SCANCODE_MINUS, SDL_SCANCODE_KP_1,
                                           SDL_SCANCODE_KP_PERIOD, SDL_SCANCODE_SEMICOLON, SDL_SCANCODE_NONUSBACKSLASH,
                                           SDL_SCANCODE_SPACE};
  unsigned long long hash = DRV_FNV;
  const bool* state;
  int scancode, unnamed = 0, numkeys = 0;
  size_t i, j;
  drvSection("keyboard: scancode and key names, the default keymap");
  for (scancode = 0; scancode < SDL_SCANCODE_COUNT; scancode++)
  {
    const char* name = SDL_GetScancodeName((SDL_Scancode)scancode);
    SDL_Keycode key = SDL_GetKeyFromScancode((SDL_Scancode)scancode, SDL_KMOD_NONE, false);
    SDL_Keymod mod = SDL_KMOD_NONE;
    SDL_Scancode back;
    if (!*name)
    {
      unnamed++;
      hash = drvHashValue(hash, key);
      continue;
    }
    back = SDL_GetScancodeFromKey(key, &mod);
    printf("%d [%s] %d", scancode, name, SDL_GetScancodeFromName(name));
    printf(" key %x [%s]", (unsigned int)key, SDL_GetKeyName(key));
    printf(" %x back %d/%x\n", (unsigned int)SDL_GetKeyFromName(SDL_GetKeyName(key)), back, (unsigned int)mod);
  }
  printf("unnamed %d %016llx\n", unnamed, hash);
  for (i = 0; i < sizeof(scancodes) / sizeof(scancodes[0]); i++)
  {
    printf("scancode %d:", scancodes[i]);
    for (j = 0; j < sizeof(mods) / sizeof(mods[0]); j++)
    {
      printf(" %x", (unsigned int)SDL_GetKeyFromScancode(scancodes[i], mods[j], false));
      printf("/%x", (unsigned int)SDL_GetKeyFromScancode(scancodes[i], mods[j], true));
    }
    printf("\n");
  }
  for (i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
  {
    SDL_Keymod mod = SDL_KMOD_NONE;
    SDL_Scancode back = SDL_GetScancodeFromKey(keys[i], &mod);
    printf("key %x [%s] scancode %d mod %x\n", (unsigned int)keys[i], SDL_GetKeyName(keys[i]), back, (unsigned int)mod);
  }
  for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
  {
    printf("name [%s] key %x", names[i], (unsigned int)SDL_GetKeyFromName(names[i]));
    printf(" scancode %d\n", SDL_GetScancodeFromName(names[i]));
  }
  printf("rename %d", SDL_SetScancodeName(SDL_SCANCODE_F13, "Macro 1"));
  printf(" [%s] by name %d", SDL_GetScancodeName(SDL_SCANCODE_F13), SDL_GetScancodeFromName("Macro 1"));
  printf(" back %d", SDL_SetScancodeName(SDL_SCANCODE_F13, "F13"));
  printf(" [%s]", SDL_GetScancodeName(SDL_SCANCODE_F13));
  printf(" out of range %d", SDL_SetScancodeName(SDL_SCANCODE_COUNT, "x"));
  printf(" [%s]\n", drvError());
  SDL_ClearError();
  SDL_SetModState(SDL_KMOD_LSHIFT | SDL_KMOD_CAPS);
  printf("mod state %x", (unsigned int)SDL_GetModState());
  SDL_ResetKeyboard();
  printf(" after reset %x", (unsigned int)SDL_GetModState());
  SDL_SetModState(SDL_KMOD_NONE);
  state = SDL_GetKeyboardState(&numkeys);
  hash = drvHash(DRV_FNV, state, (size_t)numkeys * sizeof(bool));
  printf(" state %d keys %016llx\n", numkeys, hash);
}

/* ---- the virtual joystick, as a joystick and as a gamepad ---- */

static void SDLCALL drvJoyUpdate(void* userdata) { ++*(int*)userdata; }

static void SDLCALL drvJoyPlayerIndex(void* userdata, int index)
{
  (void)userdata;
  printf("  (player index %d)\n", index);
}

static bool SDLCALL drvJoyRumble(void* userdata, Uint16 low, Uint16 high)
{
  (void)userdata;
  printf("  (rumble %u %u)\n", low, high);
  return true;
}

static bool SDLCALL drvJoyRumbleTriggers(void* userdata, Uint16 left, Uint16 right)
{
  (void)userdata;
  printf("  (trigger rumble %u %u)\n", left, right);
  return true;
}

static bool SDLCALL drvJoyLED(void* userdata, Uint8 red, Uint8 green, Uint8 blue)
{
  (void)userdata;
  printf("  (led %u %u %u)\n", red, green, blue);
  return true;
}

static bool SDLCALL drvJoyEffect(void* userdata, const void* data, int size)
{
  (void)userdata;
  printf("  (effect %d %016llx)\n", size, drvHash(DRV_FNV, data, (size_t)size));
  return true;
}

static bool SDLCALL drvJoySensors(void* userdata, bool enabled)
{
  (void)userdata;
  printf("  (sensors %d)\n", enabled);
  return true;
}

static void SDLCALL drvJoyCleanup(void* userdata)
{
  printf("  (cleanup after %d updates)\n", *(int*)userdata);
}

static void drvPrintGUID(const char* what, SDL_GUID guid)
{
  char text[33];
  Uint16 vendor = 0, product = 0, version = 0, crc = 0;
  SDL_GUID back;
  SDL_GUIDToString(guid, text, sizeof(text));
  SDL_GetJoystickGUIDInfo(guid, &vendor, &product, &version, &crc);
  printf("%s %s %04x %04x %04x %04x", what, text, vendor, product, version, crc);
  back = SDL_StringToGUID(text);
  printf(" back %d\n", memcmp(back.data, guid.data, 16) == 0);
}

static void drvPrintJoystick(SDL_Joystick* joystick)
{
  int i, dx = 0, dy = 0;
  printf("axes");
  for (i = 0; i < SDL_GetNumJoystickAxes(joystick); i++)
    printf(" %d", SDL_GetJoystickAxis(joystick, i));
  printf(" buttons");
  for (i = 0; i < SDL_GetNumJoystickButtons(joystick); i++)
    printf("%d", SDL_GetJoystickButton(joystick, i));
  printf(" hats");
  for (i = 0; i < SDL_GetNumJoystickHats(joystick); i++)
    printf(" %x", SDL_GetJoystickHat(joystick, i));
  for (i = 0; i < SDL_GetNumJoystickBalls(joystick); i++)
  {
    printf(" ball %d", SDL_GetJoystickBall(joystick, i, &dx, &dy));
    printf(" %d %d", dx, dy);
  }
  printf("\n");
}

static void drvPrintGamepad(SDL_Gamepad* gamepad)
{
  int i;
  printf("gamepad axes");
  for (i = 0; i < SDL_GAMEPAD_AXIS_COUNT; i++)
    printf(" %d", SDL_GetGamepadAxis(gamepad, (SDL_GamepadAxis)i));
  printf(" buttons ");
  for (i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; i++)
    printf("%d", SDL_GetGamepadButton(gamepad, (SDL_GamepadButton)i));
  printf("\n");
}

static void drvPrintBindings(SDL_Gamepad* gamepad)
{
  int count = 0, i;
  SDL_GamepadBinding** bindings = SDL_GetGamepadBindings(gamepad, &count);
  printf("bindings %d:", count);
  for (i = 0; i < count; i++)
  {
    const SDL_GamepadBinding* b = bindings[i];
    switch (b->input_type)
    {
    case SDL_GAMEPAD_BINDTYPE_BUTTON:
      printf(" b%d", b->input.button);
      break;
    case SDL_GAMEPAD_BINDTYPE_AXIS:
      printf(" a%d(%d,%d)", b->input.axis.axis, b->input.axis.axis_min, b->input.axis.axis_max);
      break;
    case SDL_GAMEPAD_BINDTYPE_HAT:
      printf(" h%d.%d", b->input.hat.hat, b->input.hat.hat_mask);
      break;
    default:
      printf(" none");
      break;
    }
    if (b->output_type == SDL_GAMEPAD_BINDTYPE_BUTTON)
      printf("->%s", SDL_GetGamepadStringForButton(b->output.button));
    else
      printf("->%s(%d,%d)", SDL_GetGamepadStringForAxis(b->output.axis.axis), b->output.axis.axis_min, b->output.axis.axis_max);
  }
  printf("\n");
  SDL_free(bindings);
}

static void testGamepadNames(void)
{
  static const char* const strings[] = {"a", "A", "leftx", "lefty", "lefttrigger", "dpup", "misc1", "paddle1", "touchpad",
                                        "xbox360", "ps5", "switchpro", "unknown", "", "x", "y", "b", "back"};
  int i, j;
  drvSection("gamepad names");
  for (i = 0; i <= SDL_GAMEPAD_AXIS_COUNT; i++)
    printf("axis %d [%s] %d\n", i, drvText(SDL_GetGamepadStringForAxis((SDL_GamepadAxis)i)),
           SDL_GetGamepadAxisFromString(drvText(SDL_GetGamepadStringForAxis((SDL_GamepadAxis)i))));
  for (i = 0; i <= SDL_GAMEPAD_BUTTON_COUNT; i++)
    printf("button %d [%s] %d\n", i, drvText(SDL_GetGamepadStringForButton((SDL_GamepadButton)i)),
           SDL_GetGamepadButtonFromString(drvText(SDL_GetGamepadStringForButton((SDL_GamepadButton)i))));
  for (i = 0; i <= SDL_GAMEPAD_TYPE_COUNT; i++)
  {
    printf("type %d [%s] %d labels", i, drvText(SDL_GetGamepadStringForType((SDL_GamepadType)i)),
           SDL_GetGamepadTypeFromString(drvText(SDL_GetGamepadStringForType((SDL_GamepadType)i))));
    for (j = 0; j < 4; j++)
      printf(" %d", SDL_GetGamepadButtonLabelForType((SDL_GamepadType)i, (SDL_GamepadButton)j));
    printf("\n");
  }
  for (i = 0; i < (int)(sizeof(strings) / sizeof(strings[0])); i++)
    printf("string [%s] axis %d button %d type %d\n", strings[i], SDL_GetGamepadAxisFromString(strings[i]),
           SDL_GetGamepadButtonFromString(strings[i]), SDL_GetGamepadTypeFromString(strings[i]));
}

/* A virtual gamepad of N buttons and N % 7 axes whose masks name all of SDL's controls, or none (SDL takes the first N
   then), or one of all of SDL's buttons and axes whose masks leave out button N and axis N % 6: SDL maps the controls
   the masks name, in its order, to the buttons and axes there are, leaves the rest unmapped, and starts the triggers'
   axes at their minimum. */
static void drvGamepadOf(int n, char masks)
{
  SDL_VirtualJoystickDesc desc;
  SDL_JoystickID id;
  SDL_Gamepad* gamepad;
  char* mapping;
  int axis;
  SDL_INIT_INTERFACE(&desc);
  desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
  desc.vendor_id = (Uint16)(0x4B00 + masks); /* (a GUID of its own: SDL keeps the mapping it made for a GUID) */
  desc.product_id = (Uint16)n;
  desc.nbuttons = (Uint16)n;
  desc.naxes = (Uint16)(n % (SDL_GAMEPAD_AXIS_COUNT + 1));
  if (masks != 'u')
  {
    desc.button_mask = (1u << SDL_GAMEPAD_BUTTON_COUNT) - 1;
    desc.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1;
  }
  if (masks == 'w')
  {
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.button_mask &= ~(1u << n);
    desc.axis_mask &= ~(1u << (n % SDL_GAMEPAD_AXIS_COUNT));
  }
  id = SDL_AttachVirtualJoystick(&desc);
  mapping = SDL_GetGamepadMappingForID(id);
  printf("pad %c %d: [%s]", masks, n, drvText(mapping));
  SDL_free(mapping);
  gamepad = SDL_OpenGamepad(id);
  /* (an axis set sends the driver's axes at the next update, its triggers at rest at their minimum) */
  if (desc.naxes > 0)
    SDL_SetJoystickVirtualAxis(SDL_GetGamepadJoystick(gamepad), 0, 1000);
  SDL_UpdateJoysticks();
  for (axis = 0; axis < SDL_GAMEPAD_AXIS_COUNT; axis++)
    printf(" %d", SDL_GetGamepadAxis(gamepad, (SDL_GamepadAxis)axis));
  printf("\n");
  SDL_CloseGamepad(gamepad);
  SDL_DetachVirtualJoystick(id);
}

static void testJoysticks(void)
{
  static const SDL_VirtualJoystickTouchpadDesc touchpads[1] = {{2, {0, 0, 0}}};
  static const SDL_VirtualJoystickSensorDesc sensors[2] = {{SDL_SENSOR_ACCEL, 250.0f}, {SDL_SENSOR_GYRO, 500.0f}};
  static const Uint8 effect[5] = {9, 8, 7, 6, 5};
  static const float accel[3] = {0.5f, -9.75f, 1.25f};
  static const float gyro[3] = {-0.125f, 2.0f, 0.0f};
  SDL_VirtualJoystickDesc desc;
  SDL_JoystickID id, stick;
  SDL_Joystick* joystick;
  SDL_Gamepad* gamepad;
  SDL_PropertiesID props;
  SDL_JoystickID* ids;
  char* mapping;
  char line[400];
  float data[3] = {0, 0, 0};
  Sint16 initial = 0;
  bool down = false;
  float x = 0, y = 0, pressure = 0;
  int updates = 0, count = 0, percent = 0, i, listed = 0;
  drvSection("virtual joystick and gamepad");
  printf("init %d\n", SDL_InitSubSystem(SDL_INIT_GAMEPAD));
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
  SDL_INIT_INTERFACE(&desc);
  desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
  desc.vendor_id = 0x1234;
  desc.product_id = 0x5678;
  desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
  desc.nbuttons = 18;
  desc.nhats = 1;
  desc.nballs = 1;
  desc.ntouchpads = 1;
  desc.nsensors = 2;
  desc.button_mask = 0x3FFFFu & ~(1u << SDL_GAMEPAD_BUTTON_GUIDE);
  desc.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1;
  desc.name = "kpp harness pad";
  desc.touchpads = touchpads;
  desc.sensors = sensors;
  desc.userdata = &updates;
  desc.Update = drvJoyUpdate;
  desc.SetPlayerIndex = drvJoyPlayerIndex;
  desc.Rumble = drvJoyRumble;
  desc.RumbleTriggers = drvJoyRumbleTriggers;
  desc.SetLED = drvJoyLED;
  desc.SendEffect = drvJoyEffect;
  desc.SetSensorsEnabled = drvJoySensors;
  desc.Cleanup = drvJoyCleanup;
  id = SDL_AttachVirtualJoystick(&desc);
  ids = SDL_GetJoysticks(&count);
  for (i = 0; i < count; i++)
    listed += ids[i] == id;
  SDL_free(ids);
  printf("attached %d listed %d virtual %d gamepad %d", id != 0, listed, SDL_IsJoystickVirtual(id), SDL_IsGamepad(id));
  printf(" name [%s]", drvText(SDL_GetJoystickNameForID(id)));
  printf(" [%s]", drvText(SDL_GetGamepadNameForID(id)));
  printf(" vendor %04x product %04x type %d", SDL_GetJoystickVendorForID(id), SDL_GetJoystickProductForID(id),
         SDL_GetJoystickTypeForID(id));
  printf(" gamepad type %d player %d\n", SDL_GetGamepadTypeForID(id), SDL_GetJoystickPlayerIndexForID(id));
  drvPrintGUID("guid", SDL_GetJoystickGUIDForID(id));
  mapping = SDL_GetGamepadMappingForID(id);
  printf("mapping [%s]\n", drvText(mapping));
  SDL_free(mapping);
  joystick = SDL_OpenJoystick(id);
  printf("open %d axes %d buttons %d hats %d balls %d", joystick != NULL, SDL_GetNumJoystickAxes(joystick),
         SDL_GetNumJoystickButtons(joystick), SDL_GetNumJoystickHats(joystick), SDL_GetNumJoystickBalls(joystick));
  printf(" connected %d state %d", SDL_JoystickConnected(joystick), SDL_GetJoystickConnectionState(joystick));
  printf(" power %d", SDL_GetJoystickPowerInfo(joystick, &percent));
  printf(" %d\n", percent);
  props = SDL_GetJoystickProperties(joystick);
  printf("caps rumble %d triggers %d mono %d rgb %d player %d\n",
         SDL_GetBooleanProperty(props, SDL_PROP_JOYSTICK_CAP_RUMBLE_BOOLEAN, false),
         SDL_GetBooleanProperty(props, SDL_PROP_JOYSTICK_CAP_TRIGGER_RUMBLE_BOOLEAN, false),
         SDL_GetBooleanProperty(props, SDL_PROP_JOYSTICK_CAP_MONO_LED_BOOLEAN, false),
         SDL_GetBooleanProperty(props, SDL_PROP_JOYSTICK_CAP_RGB_LED_BOOLEAN, false),
         SDL_GetBooleanProperty(props, SDL_PROP_JOYSTICK_CAP_PLAYER_LED_BOOLEAN, false));
  printf("set player %d\n", SDL_SetJoystickPlayerIndex(joystick, 2));
  printf("player %d from index %d\n", SDL_GetJoystickPlayerIndex(joystick), SDL_GetJoystickFromPlayerIndex(2) == joystick);
  drvPrintJoystick(joystick);
  for (i = 0; i < SDL_GAMEPAD_AXIS_COUNT; i++)
    SDL_SetJoystickVirtualAxis(joystick, i, (Sint16)(i * 9000 - 20000));
  for (i = 0; i < 18; i += 3)
    SDL_SetJoystickVirtualButton(joystick, i, true);
  SDL_SetJoystickVirtualHat(joystick, 0, SDL_HAT_RIGHTUP);
  SDL_SetJoystickVirtualBall(joystick, 0, 5, -7);
  SDL_SetJoystickVirtualBall(joystick, 0, 2, 3);
  SDL_SetJoystickVirtualTouchpad(joystick, 0, 1, true, 0.25f, 0.75f, 0.5f);
  printf("out of range %d", SDL_SetJoystickVirtualAxis(joystick, 6, 1));
  printf(" [%s]\n", drvError());
  SDL_ClearError();
  SDL_UpdateJoysticks();
  drvPrintJoystick(joystick);
  drvPrintJoystick(joystick);
  printf("initial %d", SDL_GetJoystickAxisInitialState(joystick, 4, &initial));
  printf(" %d\n", initial);
  gamepad = SDL_OpenGamepad(id);
  printf("gamepad %d name [%s] type %d real %d", gamepad != NULL, drvText(SDL_GetGamepadName(gamepad)),
         SDL_GetGamepadType(gamepad), SDL_GetRealGamepadType(gamepad));
  printf(" joystick %d id %d\n", SDL_GetGamepadJoystick(gamepad) == joystick, SDL_GetGamepadID(gamepad) == id);
  drvPrintGamepad(gamepad);
  drvPrintBindings(gamepad);
  printf("has axis %d button %d %d", SDL_GamepadHasAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER),
         SDL_GamepadHasButton(gamepad, SDL_GAMEPAD_BUTTON_GUIDE), SDL_GamepadHasButton(gamepad, SDL_GAMEPAD_BUTTON_SOUTH));
  printf(" label %d %d\n", SDL_GetGamepadButtonLabel(gamepad, SDL_GAMEPAD_BUTTON_SOUTH),
         SDL_GetGamepadButtonLabel(gamepad, SDL_GAMEPAD_BUTTON_NORTH));
  printf("touchpads %d fingers %d", SDL_GetNumGamepadTouchpads(gamepad), SDL_GetNumGamepadTouchpadFingers(gamepad, 0));
  printf(" finger %d", SDL_GetGamepadTouchpadFinger(gamepad, 0, 1, &down, &x, &y, &pressure));
  printf(" %d %08x %08x %08x\n", down, drvFloatBits(x), drvFloatBits(y), drvFloatBits(pressure));
  printf("sensors %d %d %d", SDL_GamepadHasSensor(gamepad, SDL_SENSOR_ACCEL), SDL_GamepadHasSensor(gamepad, SDL_SENSOR_GYRO),
         SDL_GamepadHasSensor(gamepad, SDL_SENSOR_ACCEL_L));
  printf(" rate %08x\n", drvFloatBits(SDL_GetGamepadSensorDataRate(gamepad, SDL_SENSOR_GYRO)));
  printf("enable %d\n", SDL_SetGamepadSensorEnabled(gamepad, SDL_SENSOR_ACCEL, true));
  printf("enable %d", SDL_SetGamepadSensorEnabled(gamepad, SDL_SENSOR_GYRO, true));
  printf(" enabled %d\n", SDL_GamepadSensorEnabled(gamepad, SDL_SENSOR_GYRO));
  printf("send %d", SDL_SendJoystickVirtualSensorData(joystick, SDL_SENSOR_ACCEL, 1000, accel, 3));
  printf(" %d\n", SDL_SendJoystickVirtualSensorData(joystick, SDL_SENSOR_GYRO, 2000, gyro, 3));
  SDL_UpdateJoysticks();
  printf("sensor data %d", SDL_GetGamepadSensorData(gamepad, SDL_SENSOR_ACCEL, data, 3));
  printf(" %08x %08x %08x", drvFloatBits(data[0]), drvFloatBits(data[1]), drvFloatBits(data[2]));
  printf(" %d", SDL_GetGamepadSensorData(gamepad, SDL_SENSOR_GYRO, data, 3));
  printf(" %08x %08x %08x\n", drvFloatBits(data[0]), drvFloatBits(data[1]), drvFloatBits(data[2]));
  /* (the driver's sensors off with the last one, and on with the first) */
  printf("disable gyro %d\n", SDL_SetGamepadSensorEnabled(gamepad, SDL_SENSOR_GYRO, false));
  printf("disable accel %d\n", SDL_SetGamepadSensorEnabled(gamepad, SDL_SENSOR_ACCEL, false));
  printf("disable again %d\n", SDL_SetGamepadSensorEnabled(gamepad, SDL_SENSOR_ACCEL, false));
  printf("enable accel %d\n", SDL_SetGamepadSensorEnabled(gamepad, SDL_SENSOR_ACCEL, true));
  printf(" enabled %d\n", SDL_GamepadSensorEnabled(gamepad, SDL_SENSOR_ACCEL));
  /* (a rumble of no duration lasts until it is turned off: an update in between leaves it on, so the driver hears of
     its end after "updated") */
  printf("rumble %d\n", SDL_RumbleGamepad(gamepad, 1000, 2000, 0));
  SDL_UpdateJoysticks();
  printf("updated\n");
  printf("rumble off %d\n", SDL_RumbleJoystick(joystick, 0, 0, 0));
  printf("triggers %d\n", SDL_RumbleGamepadTriggers(gamepad, 300, 400, 0));
  SDL_UpdateJoysticks();
  printf("updated\n");
  printf("triggers off %d\n", SDL_RumbleJoystickTriggers(joystick, 0, 0, 0));
  printf("led %d\n", SDL_SetGamepadLED(gamepad, 10, 20, 30));
  printf("effect %d\n", SDL_SendGamepadEffect(gamepad, effect, (int)sizeof(effect)));
  SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, 32767);
  SDL_SetJoystickVirtualButton(joystick, 0, false);
  SDL_SetJoystickVirtualTouchpad(joystick, 0, 1, false, 0.5f, 0.5f, 0.0f);
  SDL_UpdateJoysticks();
  drvPrintGamepad(gamepad);
  drvDrainEvents("events");
  /* a joystick that is no gamepad until a mapping names it */
  SDL_INIT_INTERFACE(&desc);
  desc.type = SDL_JOYSTICK_TYPE_FLIGHT_STICK;
  desc.vendor_id = 0x4321;
  desc.product_id = 0x0042;
  desc.naxes = 4;
  desc.nbuttons = 6;
  desc.nhats = 1;
  stick = SDL_AttachVirtualJoystick(&desc);
  printf("stick name [%s] gamepad %d type %d\n", drvText(SDL_GetJoystickNameForID(stick)), SDL_IsGamepad(stick),
         SDL_GetJoystickTypeForID(stick));
  drvPrintGUID("stick guid", SDL_GetJoystickGUIDForID(stick));
  SDL_GUIDToString(SDL_GetJoystickGUIDForID(stick), line, sizeof(line));
  SDL_strlcat(line, ",Harness Stick,a:b0,b:b1,x:b2,y:b3,back:b4,start:b5,leftx:a0,lefty:a1~,+rightx:a2,-rightx:a3,"
                    "lefttrigger:+a2,righttrigger:-a3~,dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8,", sizeof(line));
  printf("add mapping %d", SDL_AddGamepadMapping(line));
  printf(" gamepad %d [%s]\n", SDL_IsGamepad(stick), drvText(SDL_GetGamepadNameForID(stick)));
  mapping = SDL_GetGamepadMappingForID(stick);
  printf("mapping [%s]\n", drvText(mapping));
  SDL_free(mapping);
  gamepad = SDL_OpenGamepad(stick);
  joystick = SDL_GetGamepadJoystick(gamepad);
  drvPrintBindings(gamepad);
  SDL_SetJoystickVirtualAxis(joystick, 0, -32768);
  SDL_SetJoystickVirtualAxis(joystick, 1, 12345);
  SDL_SetJoystickVirtualAxis(joystick, 2, 20000);
  SDL_SetJoystickVirtualAxis(joystick, 3, -16000);
  SDL_SetJoystickVirtualButton(joystick, 2, true);
  SDL_SetJoystickVirtualButton(joystick, 5, true);
  SDL_SetJoystickVirtualHat(joystick, 0, SDL_HAT_LEFTDOWN);
  SDL_UpdateJoysticks();
  drvPrintJoystick(joystick);
  drvPrintGamepad(gamepad);
  printf("set mapping %d\n", SDL_SetGamepadMapping(stick, "00000000000000000000000000000000,Renamed,a:b5,leftx:a3,"));
  mapping = SDL_GetGamepadMapping(gamepad);
  printf("mapping [%s] name [%s]\n", drvText(mapping), drvText(SDL_GetGamepadName(gamepad)));
  SDL_free(mapping);
  drvPrintGamepad(gamepad);
  /* (triggers on axes the stick does not have: SDL leaves them) */
  printf("set mapping %d\n",
         SDL_SetGamepadMapping(stick, "00000000000000000000000000000000,Missing,leftx:a0,lefttrigger:a4,righttrigger:a9,"));
  drvPrintGamepad(gamepad);
  printf("bad mapping %d", SDL_AddGamepadMapping("not a mapping"));
  printf(" [%s]", drvError());
  SDL_ClearError();
  printf(" no name %d", SDL_AddGamepadMapping("03000000000000000000000000000000"));
  printf(" [%s]\n", drvError());
  SDL_ClearError();
  {
    static const char database[] = "# a comment line\n"
                                   "03000000aaaa0000bbbb000000000000,From IO One,a:b0,b:b1,platform:Linux,\n"
                                   "03000000aaaa0000cccc000000000000,From IO Other,a:b1,b:b0,platform:Windows,\n"
                                   "\n"
                                   "03000000aaaa0000dddd000000000000,From IO Hint,a:b0,hint:!SDL_HARNESS_UNSET:=1,\n"
                                   "xinput,From IO XInput,a:b0,\n";
    char** mappings;
    unsigned long long all = DRV_FNV;
    printf("from io %d", SDL_AddGamepadMappingsFromIO(SDL_IOFromConstMem(database, sizeof(database) - 1), true));
    mappings = SDL_GetGamepadMappings(&count);
    for (i = 0; i < count; i++)
      all = drvHashText(all, mappings[i]);
    printf(" mappings %d %016llx\n", count, all);
    SDL_free(mappings);
  }
  drvDrainEvents("stick events");
  SDL_CloseGamepad(gamepad);
  printf("detach %d\n", SDL_DetachVirtualJoystick(stick));
  gamepad = SDL_GetGamepadFromID(id);
  joystick = SDL_GetJoystickFromID(id);
  SDL_CloseGamepad(gamepad);
  SDL_CloseJoystick(joystick);
  printf("detach %d\n", SDL_DetachVirtualJoystick(id));
  printf("detached %d", SDL_DetachVirtualJoystick(id));
  printf(" [%s]\n", drvError());
  SDL_ClearError();
  drvDrainEvents("detach events");
  for (i = 0; i <= SDL_GAMEPAD_BUTTON_COUNT; i++)
    drvGamepadOf(i, 'm');
  for (i = 0; i <= SDL_GAMEPAD_BUTTON_COUNT; i++)
    drvGamepadOf(i, 'u');
  for (i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; i++)
    drvGamepadOf(i, 'w');
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
  SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
  printf("quit %d\n", SDL_WasInit(SDL_INIT_JOYSTICK) != 0);
}

/* ---- video on the dummy driver: displays, windows, the input a video driver gives them, the clipboard ---- */

/* An operation's result, and SDL's error where it failed (the dummy driver has no window manager: SDL says which of its
   operations it does not support) */
static void drvResult(const char* what, bool result)
{
  printf(" %s %d", what, result);
  if (result)
    return;
  printf(" [%s]", drvError());
  SDL_ClearError();
}

static void drvPrintDisplayMode(const char* what, const SDL_DisplayMode* mode)
{
  if (!mode)
  {
    printf("%s none [%s]\n", what, drvError());
    SDL_ClearError();
    return;
  }
  printf("%s %u %dx%d %s density %08x refresh %08x %d/%d\n", what, mode->displayID, mode->w, mode->h, drvFormatName(mode->format),
         drvFloatBits(mode->pixel_density), drvFloatBits(mode->refresh_rate), mode->refresh_rate_numerator,
         mode->refresh_rate_denominator);
}

static void testDisplays(void)
{
  SDL_DisplayID* displays;
  SDL_DisplayMode** modes;
  SDL_DisplayMode closest;
  SDL_Rect bounds = {0, 0, 0, 0}, far = {3000, -40, 20, 20};
  SDL_Point point = {5000, 5};
  int count = 0, modeCount = 0, i, j;
  drvSection("video: drivers and displays");
  printf("drivers");
  for (i = 0; i < SDL_GetNumVideoDrivers(); i++)
    printf(" %s", SDL_GetVideoDriver(i));
  printf("\n");
  printf("init %d", SDL_InitSubSystem(SDL_INIT_VIDEO));
  printf(" driver %s theme %d\n", drvText(SDL_GetCurrentVideoDriver()), SDL_GetSystemTheme());
  displays = SDL_GetDisplays(&count);
  printf("displays %d primary %u\n", count, SDL_GetPrimaryDisplay());
  for (i = 0; i < count; i++)
  {
    SDL_DisplayID display = displays[i];
    printf("display %u [%s]", display, drvText(SDL_GetDisplayName(display)));
    SDL_GetDisplayBounds(display, &bounds);
    printf(" bounds %d %d %d %d", bounds.x, bounds.y, bounds.w, bounds.h);
    SDL_GetDisplayUsableBounds(display, &bounds);
    printf(" usable %d %d %d %d", bounds.x, bounds.y, bounds.w, bounds.h);
    printf(" scale %08x orientation %d %d\n", drvFloatBits(SDL_GetDisplayContentScale(display)),
           SDL_GetNaturalDisplayOrientation(display), SDL_GetCurrentDisplayOrientation(display));
    drvPrintDisplayMode("desktop", SDL_GetDesktopDisplayMode(display));
    drvPrintDisplayMode("current", SDL_GetCurrentDisplayMode(display));
    modes = SDL_GetFullscreenDisplayModes(display, &modeCount);
    printf("fullscreen modes %d\n", modeCount);
    for (j = 0; j < modeCount; j++)
      drvPrintDisplayMode(" mode", modes[j]);
    SDL_free(modes);
    SDL_zero(closest);
    printf("closest %d", SDL_GetClosestFullscreenDisplayMode(display, 800, 600, 60.0f, false, &closest));
    drvPrintDisplayMode("", &closest);
    printf("closest larger %d", SDL_GetClosestFullscreenDisplayMode(display, 4000, 3000, 0.0f, true, &closest));
    printf(" [%s]\n", drvError());
    SDL_ClearError();
    drvPrintProperties(SDL_GetDisplayProperties(display), "display");
  }
  SDL_free(displays);
  printf("for point %u rect %u\n", SDL_GetDisplayForPoint(&point), SDL_GetDisplayForRect(&far));
  printf("screen saver %d", SDL_ScreenSaverEnabled());
  SDL_DisableScreenSaver();
  printf(" %d", SDL_ScreenSaverEnabled());
  SDL_EnableScreenSaver();
  printf(" %d\n", SDL_ScreenSaverEnabled());
  drvDrainEvents("display events");
  SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

static void drvPrintWindow(SDL_Window* window)
{
  int x = 0, y = 0, w = 0, h = 0, pw = 0, ph = 0;
  SDL_GetWindowPosition(window, &x, &y);
  SDL_GetWindowSize(window, &w, &h);
  SDL_GetWindowSizeInPixels(window, &pw, &ph);
  printf("window %u flags %llx at %d %d size %d %d pixels %d %d", SDL_GetWindowID(window),
         (unsigned long long)SDL_GetWindowFlags(window), x, y, w, h, pw, ph);
  printf(" density %08x scale %08x %s display %u\n", drvFloatBits(SDL_GetWindowPixelDensity(window)),
         drvFloatBits(SDL_GetWindowDisplayScale(window)), drvFormatName(SDL_GetWindowPixelFormat(window)),
         SDL_GetDisplayForWindow(window));
}

/* (where a window is and its size, as its last moved and resized events left them) */
static void drvPrintPlace(SDL_Window* window)
{
  int x = 0, y = 0, w = 0, h = 0;
  SDL_GetWindowPosition(window, &x, &y);
  SDL_GetWindowSize(window, &w, &h);
  printf(" (%d %d %dx%d)", x, y, w, h);
}

static void testWindows(void)
{
  SDL_Window* window;
  SDL_Window* child;
  SDL_Window* popup;
  SDL_Window** windows;
  SDL_Surface* surface;
  SDL_Surface* icon;
  SDL_DisplayMode mode;
  const SDL_DisplayMode* fullscreen;
  SDL_Rect rects[2] = {{10, 20, 30, 40}, {100, 5, 7, 300}};
  float minAspect = 0, maxAspect = 0;
  int count = 0, w = 0, h = 0, top = 0, left = 0, bottom = 0, right = 0, vsync = 0;
  drvSection("video: windows, their sizes, positions, flags and surfaces");
  if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
    drvFail("SDL_InitSubSystem");
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
  window = SDL_CreateWindow("kpp harness", 320, 200, SDL_WINDOW_RESIZABLE);
  if (!window)
    drvFail("SDL_CreateWindow");
  drvPrintWindow(window);
  drvDrainEvents("created");
  drvResult("title", SDL_SetWindowTitle(window, "kpp harness \xc3\xa9"));
  printf(" [%s]", SDL_GetWindowTitle(window));
  drvResult("move", SDL_SetWindowPosition(window, 100, 50));
  drvResult("resize", SDL_SetWindowSize(window, 640, 480));
  drvResult("sync", SDL_SyncWindow(window));
  printf("\n");
  drvPrintWindow(window);
  drvDrainEvents("moved and resized");
  /* (along one axis at a time: a move or a size the same in x alone, or in y alone, is still one) */
  drvResult("move down", SDL_SetWindowPosition(window, 100, 60));
  drvPrintPlace(window);
  drvResult("right", SDL_SetWindowPosition(window, 110, 60));
  drvPrintPlace(window);
  drvResult("up", SDL_SetWindowPosition(window, 110, 50));
  drvPrintPlace(window);
  drvResult("left", SDL_SetWindowPosition(window, 100, 50));
  drvPrintPlace(window);
  drvResult("taller", SDL_SetWindowSize(window, 640, 490));
  drvPrintPlace(window);
  drvResult("wider", SDL_SetWindowSize(window, 650, 490));
  drvPrintPlace(window);
  drvResult("shorter", SDL_SetWindowSize(window, 650, 480));
  drvPrintPlace(window);
  drvResult("narrower", SDL_SetWindowSize(window, 640, 480));
  drvPrintPlace(window);
  drvResult("sync", SDL_SyncWindow(window));
  printf("\n");
  drvDrainEvents("moved and resized along one axis");
  drvResult("minimum", SDL_SetWindowMinimumSize(window, 200, 150));
  drvResult("maximum", SDL_SetWindowMaximumSize(window, 800, 600));
  drvResult("too wide", SDL_SetWindowSize(window, 1000, 100));
  SDL_GetWindowMinimumSize(window, &w, &h);
  printf(" min %d %d", w, h);
  SDL_GetWindowMaximumSize(window, &w, &h);
  printf(" max %d %d", w, h);
  drvResult("minimum over maximum", SDL_SetWindowMinimumSize(window, 900, 100));
  drvResult("aspect", SDL_SetWindowAspectRatio(window, 1.5f, 2.0f));
  SDL_GetWindowAspectRatio(window, &minAspect, &maxAspect);
  printf(" %08x %08x\n", drvFloatBits(minAspect), drvFloatBits(maxAspect));
  drvPrintWindow(window);
  drvResult("borders", SDL_GetWindowBordersSize(window, &top, &left, &bottom, &right));
  printf(" %d %d %d %d", top, left, bottom, right);
  drvResult("bordered", SDL_SetWindowBordered(window, false));
  drvResult("resizable", SDL_SetWindowResizable(window, false));
  drvResult("resizable", SDL_SetWindowResizable(window, true));
  drvResult("on top", SDL_SetWindowAlwaysOnTop(window, true));
  drvResult("opacity", SDL_SetWindowOpacity(window, 0.5f));
  printf(" %08x\n", drvFloatBits(SDL_GetWindowOpacity(window)));
  drvResult("focusable", SDL_SetWindowFocusable(window, false));
  drvResult("focusable", SDL_SetWindowFocusable(window, true));
  drvResult("maximize", SDL_MaximizeWindow(window));
  drvResult("minimize", SDL_MinimizeWindow(window));
  drvResult("restore", SDL_RestoreWindow(window));
  drvResult("flash", SDL_FlashWindow(window, SDL_FLASH_BRIEFLY));
  drvResult("progress", SDL_SetWindowProgressState(window, SDL_PROGRESS_STATE_NORMAL));
  drvResult("progress value", SDL_SetWindowProgressValue(window, 0.25f));
  printf(" %d %08x\n", SDL_GetWindowProgressState(window), drvFloatBits(SDL_GetWindowProgressValue(window)));
  icon = drvPicture(16, 16);
  drvResult("icon", SDL_SetWindowIcon(window, icon));
  SDL_DestroySurface(icon);
  drvResult("mouse grab", SDL_SetWindowMouseGrab(window, true));
  drvResult("keyboard grab", SDL_SetWindowKeyboardGrab(window, true));
  printf(" grabbed %d %d %d", SDL_GetWindowMouseGrab(window), SDL_GetWindowKeyboardGrab(window),
         SDL_GetGrabbedWindow() == window);
  drvResult("mouse rect", SDL_SetWindowMouseRect(window, &rects[0]));
  printf(" %d", SDL_GetWindowMouseRect(window) != NULL);
  drvResult("ungrab", SDL_SetWindowMouseGrab(window, false));
  drvResult("ungrab", SDL_SetWindowKeyboardGrab(window, false));
  printf("\n");
  drvPrintWindow(window);
  drvDrainEvents("flags");
  drvResult("fullscreen", SDL_SetWindowFullscreen(window, true));
  drvResult("sync", SDL_SyncWindow(window));
  fullscreen = SDL_GetWindowFullscreenMode(window);
  printf(" exclusive %d\n", fullscreen != NULL);
  drvPrintWindow(window);
  drvDrainEvents("fullscreen");
  SDL_zero(mode);
  printf("closest %d", SDL_GetClosestFullscreenDisplayMode(SDL_GetDisplayForWindow(window), 1024, 768, 0.0f, false, &mode));
  drvResult("exclusive mode", SDL_SetWindowFullscreenMode(window, &mode));
  drvResult("sync", SDL_SyncWindow(window));
  fullscreen = SDL_GetWindowFullscreenMode(window);
  printf(" mode %d\n", fullscreen != NULL);
  drvPrintWindow(window);
  drvResult("windowed", SDL_SetWindowFullscreen(window, false));
  drvResult("desktop mode", SDL_SetWindowFullscreenMode(window, NULL));
  drvResult("sync", SDL_SyncWindow(window));
  printf("\n");
  drvPrintWindow(window);
  drvDrainEvents("windowed");
  drvResult("hide", SDL_HideWindow(window));
  printf(" flags %llx", (unsigned long long)SDL_GetWindowFlags(window));
  drvResult("show", SDL_ShowWindow(window));
  drvResult("raise", SDL_RaiseWindow(window));
  printf("\n");
  drvDrainEvents("hidden and shown");
  child = SDL_CreateWindow("child", 100, 80, SDL_WINDOW_HIDDEN | SDL_WINDOW_UTILITY);
  drvResult("child", child != NULL);
  drvResult("parent", SDL_SetWindowParent(child, window));
  drvResult("modal", SDL_SetWindowModal(child, true));
  printf(" parent %d", SDL_GetWindowParent(child) == window);
  popup = SDL_CreatePopupWindow(window, 10, 10, 50, 40, SDL_WINDOW_TOOLTIP);
  drvResult("popup", popup != NULL);
  popup = SDL_CreatePopupWindow(window, 10, 10, 50, 40, 0);
  drvResult("popup without a kind", popup != NULL);
  windows = SDL_GetWindows(&count);
  printf(" windows %d", count);
  SDL_free(windows);
  printf(" from id %d\n", SDL_GetWindowFromID(SDL_GetWindowID(window)) == window);
  drvPrintWindow(child);
  drvPrintProperties(SDL_GetWindowProperties(window), "window");
  surface = SDL_GetWindowSurface(window);
  printf("surface %d has %d", surface != NULL, SDL_WindowHasSurface(window));
  if (surface)
    printf(" %s %d %d", drvFormatName(surface->format), surface->w, surface->h);
  printf(" %016llx\n", drvSurfaceHash(surface));
  SDL_FillSurfaceRect(surface, NULL, SDL_MapSurfaceRGB(surface, 10, 20, 30));
  SDL_FillSurfaceRects(surface, rects, 2, SDL_MapSurfaceRGB(surface, 200, 100, 50));
  icon = drvPicture(64, 48);
  SDL_BlitSurface(icon, NULL, surface, &rects[1]);
  SDL_DestroySurface(icon);
  drvResult("update", SDL_UpdateWindowSurface(window));
  drvResult("update rects", SDL_UpdateWindowSurfaceRects(window, rects, 2));
  drvResult("vsync", SDL_SetWindowSurfaceVSync(window, 1));
  drvResult("get vsync", SDL_GetWindowSurfaceVSync(window, &vsync));
  printf(" %d %016llx\n", vsync, drvSurfaceHash(surface));
  drvResult("resize", SDL_SetWindowSize(window, 300, 220));
  surface = SDL_GetWindowSurface(window);
  printf(" surface %d %d %016llx", surface ? surface->w : -1, surface ? surface->h : -1, drvSurfaceHash(surface));
  drvResult("destroy surface", SDL_DestroyWindowSurface(window));
  printf(" has %d\n", SDL_WindowHasSurface(window));
  drvDrainEvents("child and surface");
  SDL_DestroyWindow(child);
  SDL_DestroyWindow(window);
  windows = SDL_GetWindows(&count);
  printf("destroyed: windows %d\n", count);
  SDL_free(windows);
  drvDrainEvents("destroyed");
  SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

/* What a video driver gives SDL as input (events/SDL_events_c.h): a keyboard and a mouse of their own, focus on a
   window, keys, text, motion, buttons and wheels; SDL makes the events, the keymap's keys, the modifiers, the clicks
   and the states of them */
static void drvKey(SDL_Scancode scancode, bool down)
{
  static Uint64 time = 1000;
  time += 10;
  SDL_SendKeyboardKey(time, 77, (int)scancode + 1000, scancode, down);
}

static void drvTap(SDL_Scancode scancode)
{
  drvKey(scancode, true);
  drvKey(scancode, false);
}

static void testInput(void)
{
  static const Uint8 cursorData[8] = {0x18, 0x3C, 0x7E, 0xFF, 0x18, 0x18, 0x18, 0x00};
  static const Uint8 cursorMask[8] = {0x3C, 0x7E, 0xFF, 0xFF, 0x3C, 0x3C, 0x3C, 0x18};
  SDL_Window* window;
  SDL_Keymap* keymap;
  SDL_Keymod mod = SDL_KMOD_NONE;
  SDL_Cursor* cursor;
  SDL_Cursor* colored;
  SDL_Surface* picture;
  SDL_KeyboardID* keyboards;
  SDL_MouseID* mice;
  const bool* state;
  SDL_Rect area = {0, 0, 0, 0}, wanted = {40, 50, 100, 20};
  float x = 0, y = 0;
  int count = 0, cursorAt = -1, numkeys = 0, i;
  Uint64 time = 5000;
  drvSection("video: keyboard, text and mouse input to a window");
  /* (every click within the double click time: the clock decides none) */
  SDL_SetHint(SDL_HINT_MOUSE_DOUBLE_CLICK_TIME, "1000000");
  if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
    drvFail("SDL_InitSubSystem");
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
  window = SDL_CreateWindow("input", 400, 300, 0);
  if (!window)
    drvFail("SDL_CreateWindow");
  SDL_AddKeyboard(77, "harness keyboard");
  SDL_AddMouse(78, "harness mouse");
  keyboards = SDL_GetKeyboards(&count);
  printf("keyboards %d", count);
  for (i = 0; i < count; i++)
    printf(" %u [%s]", keyboards[i], drvText(SDL_GetKeyboardNameForID(keyboards[i])));
  SDL_free(keyboards);
  mice = SDL_GetMice(&count);
  printf(" mice %d", count);
  for (i = 0; i < count; i++)
    printf(" %u [%s]", mice[i], drvText(SDL_GetMouseNameForID(mice[i])));
  SDL_free(mice);
  printf(" has %d %d\n", SDL_HasKeyboard(), SDL_HasMouse());
  drvResult("keyboard focus", SDL_SetKeyboardFocus(window));
  SDL_SetMouseFocus(window);
  printf(" focus %d %d\n", SDL_GetKeyboardFocus() == window, SDL_GetMouseFocus() == window);
  drvDrainEvents("focus");
  drvTap(SDL_SCANCODE_A);
  drvKey(SDL_SCANCODE_LSHIFT, true);
  drvTap(SDL_SCANCODE_A);
  drvTap(SDL_SCANCODE_1);
  drvKey(SDL_SCANCODE_RALT, true);
  printf("mods %x", (unsigned int)SDL_GetModState());
  state = SDL_GetKeyboardState(&numkeys);
  printf(" state %d %d %d %d\n", state[SDL_SCANCODE_LSHIFT], state[SDL_SCANCODE_RALT], state[SDL_SCANCODE_A], numkeys);
  drvKey(SDL_SCANCODE_RALT, false);
  drvKey(SDL_SCANCODE_LSHIFT, false);
  drvKey(SDL_SCANCODE_B, true);
  drvKey(SDL_SCANCODE_B, true);
  drvKey(SDL_SCANCODE_B, false);
  drvTap(SDL_SCANCODE_CAPSLOCK);
  drvTap(SDL_SCANCODE_C);
  printf("caps %x", (unsigned int)SDL_GetModState());
  drvTap(SDL_SCANCODE_CAPSLOCK);
  drvTap(SDL_SCANCODE_NUMLOCKCLEAR);
  drvTap(SDL_SCANCODE_KP_1);
  printf(" num %x\n", (unsigned int)SDL_GetModState());
  drvTap(SDL_SCANCODE_NUMLOCKCLEAR);
  drvDrainEvents("keys");
  /* a keymap of the driver's: Y and Z swapped, a key of its own, the number row's symbols */
  keymap = SDL_CreateKeymap(true);
  for (i = SDL_SCANCODE_A; i <= SDL_SCANCODE_Z; i++)
  {
    SDL_Keycode key = SDLK_A + (SDL_Keycode)(i - SDL_SCANCODE_A);
    if (i == SDL_SCANCODE_Y || i == SDL_SCANCODE_Z)
      key = i == SDL_SCANCODE_Y ? SDLK_Z : SDLK_Y;
    SDL_SetKeymapEntry(keymap, (SDL_Scancode)i, SDL_KMOD_NONE, key);
    SDL_SetKeymapEntry(keymap, (SDL_Scancode)i, SDL_KMOD_SHIFT, key - 32);
  }
  for (i = SDL_SCANCODE_1; i <= SDL_SCANCODE_0; i++)
  {
    SDL_SetKeymapEntry(keymap, (SDL_Scancode)i, SDL_KMOD_NONE, (SDL_Keycode)"&\xe9\"'(-\xe8_\xe7\xe0"[i - SDL_SCANCODE_1] & 0xFF);
    SDL_SetKeymapEntry(keymap, (SDL_Scancode)i, SDL_KMOD_SHIFT,
                       (SDL_Keycode)(i == SDL_SCANCODE_0 ? '0' : '1' + (i - SDL_SCANCODE_1)));
  }
  SDL_SetKeymapEntry(keymap, SDL_SCANCODE_NONUSBACKSLASH, SDL_KMOD_NONE, 0xF1);
  SDL_SetKeymap(keymap, true);
  printf("keymap: y %x z %x", (unsigned int)SDL_GetKeyFromScancode(SDL_SCANCODE_Y, SDL_KMOD_NONE, false),
         (unsigned int)SDL_GetKeyFromScancode(SDL_SCANCODE_Z, SDL_KMOD_NONE, false));
  printf(" 2 %x/%x", (unsigned int)SDL_GetKeyFromScancode(SDL_SCANCODE_2, SDL_KMOD_NONE, false),
         (unsigned int)SDL_GetKeyFromScancode(SDL_SCANCODE_2, SDL_KMOD_NONE, true));
  printf(" key z %d", SDL_GetScancodeFromKey(SDLK_Z, &mod));
  printf("/%x", (unsigned int)mod);
  printf(" n tilde %d [%s]\n", SDL_GetScancodeFromKey(0xF1, &mod), SDL_GetKeyName(0xF1));
  drvTap(SDL_SCANCODE_Y);
  drvTap(SDL_SCANCODE_2);
  drvTap(SDL_SCANCODE_NONUSBACKSLASH);
  SDL_SetKeymap(NULL, true);
  drvTap(SDL_SCANCODE_Y);
  drvDrainEvents("keymap");
  drvResult("text input", SDL_StartTextInput(window));
  printf(" active %d", SDL_TextInputActive(window));
  drvResult("area", SDL_SetTextInputArea(window, &wanted, 7));
  drvResult("get area", SDL_GetTextInputArea(window, &area, &cursorAt));
  printf(" %d %d %d %d %d\n", area.x, area.y, area.w, area.h, cursorAt);
  SDL_SendKeyboardText("h\xc3\xa9llo \xe2\x82\xac");
  SDL_SendEditingText("comp", 1, 2);
  SDL_SendEditingText("", 0, 0);
  SDL_SendKeyboardText("a text of more than one event's 32 bytes, which SDL sends in one piece in SDL3");
  drvResult("clear", SDL_ClearComposition(window));
  drvResult("stop", SDL_StopTextInput(window));
  printf(" active %d\n", SDL_TextInputActive(window));
  SDL_SendKeyboardText("dropped");
  drvDrainEvents("text");
  SDL_SendMouseMotion(time++, window, 78, false, 10.5f, 20.25f);
  SDL_SendMouseButton(time++, window, 78, SDL_BUTTON_LEFT, true);
  SDL_SendMouseButton(time++, window, 78, SDL_BUTTON_LEFT, false);
  SDL_SendMouseButton(time++, window, 78, SDL_BUTTON_LEFT, true);
  SDL_SendMouseButton(time++, window, 78, SDL_BUTTON_LEFT, false);
  SDL_SendMouseMotion(time++, window, 78, false, 200.0f, 150.0f);
  SDL_SendMouseButton(time++, window, 78, SDL_BUTTON_RIGHT, true);
  printf("mouse state %x", SDL_GetMouseState(&x, &y));
  printf(" %08x %08x", drvFloatBits(x), drvFloatBits(y));
  SDL_SendMouseButton(time++, window, 78, SDL_BUTTON_RIGHT, false);
  SDL_SendMouseButton(time++, window, 78, SDL_BUTTON_LEFT, true);
  SDL_SendMouseButton(time++, window, 78, SDL_BUTTON_LEFT, false);
  SDL_SendMouseWheel(time++, window, 78, 0.5f, -1.0f, SDL_MOUSEWHEEL_NORMAL);
  SDL_SendMouseWheel(time++, window, 78, -2.0f, 3.25f, SDL_MOUSEWHEEL_FLIPPED);
  SDL_SendMouseMotion(time++, window, 78, false, 450.0f, -10.0f);
  printf(" outside %x", SDL_GetMouseState(&x, &y));
  printf(" %08x %08x", drvFloatBits(x), drvFloatBits(y));
  printf(" relative %x", SDL_GetRelativeMouseState(&x, &y));
  printf(" %08x %08x\n", drvFloatBits(x), drvFloatBits(y));
  drvDrainEvents("mouse");
  drvResult("relative mode", SDL_SetWindowRelativeMouseMode(window, true));
  printf(" %d", SDL_GetWindowRelativeMouseMode(window));
  SDL_SendMouseMotion(time++, window, 78, true, 3.0f, -4.0f);
  SDL_SendMouseMotion(time++, window, 78, true, 0.25f, 0.5f);
  printf(" relative %x", SDL_GetRelativeMouseState(&x, &y));
  printf(" %08x %08x", drvFloatBits(x), drvFloatBits(y));
  SDL_SetMouseFocus(NULL); /* (the mouse leaves the window, which keeps the keyboard's focus: it stays out) */
  drvResult("absolute", SDL_SetWindowRelativeMouseMode(window, false));
  printf(" mouse focus %d", SDL_GetMouseFocus() == window);
  SDL_SetMouseFocus(window);
  SDL_WarpMouseInWindow(window, 5.0f, 6.0f);
  printf(" warped %x", SDL_GetMouseState(&x, &y));
  printf(" %08x %08x\n", drvFloatBits(x), drvFloatBits(y));
  drvDrainEvents("relative and warped");
  cursor = SDL_CreateCursor(cursorData, cursorMask, 8, 8, 3, 0);
  picture = drvPicture(12, 10);
  colored = SDL_CreateColorCursor(picture, 2, 3);
  printf("cursors %d %d", cursor != NULL, colored != NULL);
  printf(" bad hot spot %d", SDL_CreateColorCursor(picture, 12, 0) != NULL);
  printf(" [%s]", drvError());
  SDL_ClearError();
  SDL_DestroySurface(picture);
  drvResult("set", SDL_SetCursor(cursor));
  printf(" current %d", SDL_GetCursor() == cursor);
  drvResult("set colored", SDL_SetCursor(colored));
  drvResult("hide", SDL_HideCursor());
  printf(" visible %d", SDL_CursorVisible());
  drvResult("show", SDL_ShowCursor());
  printf(" visible %d", SDL_CursorVisible());
  printf(" system %d", SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_WAIT) != NULL);
  printf(" [%s]", drvError());
  SDL_ClearError();
  printf(" default %d\n", SDL_GetDefaultCursor() != NULL);
  SDL_SetCursor(SDL_GetDefaultCursor());
  SDL_DestroyCursor(cursor);
  SDL_DestroyCursor(colored);
  drvResult("unfocus", SDL_SetKeyboardFocus(NULL));
  SDL_SetMouseFocus(NULL);
  SDL_RemoveKeyboard(77);
  SDL_RemoveMouse(78);
  printf(" has %d %d\n", SDL_HasKeyboard(), SDL_HasMouse());
  drvDrainEvents("removed");
  SDL_DestroyWindow(window);
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
  SDL_QuitSubSystem(SDL_INIT_VIDEO);
  SDL_ResetHint(SDL_HINT_MOUSE_DOUBLE_CLICK_TIME);
}

static const void* SDLCALL drvClipboardData(void* userdata, const char* mimeType, size_t* size)
{
  static char reply[64];
  int* calls = (int*)userdata;
  ++*calls;
  if (mimeType == NULL)
  {
    *size = 0;
    return NULL;
  }
  SDL_snprintf(reply, sizeof(reply), "data %d of %s", *calls, mimeType);
  *size = strlen(reply);
  return reply;
}

static void SDLCALL drvClipboardCleanup(void* userdata)
{
  printf(" (clipboard cleanup after %d)", *(int*)userdata);
}

static void testClipboard(void)
{
  static const char* const mimeTypes[] = {"text/plain;charset=utf-8", "application/x-kpp-harness"};
  char* text;
  char** types;
  void* data;
  size_t size = 0, typeCount = 0, i;
  int calls = 0;
  drvSection("video: the clipboard and the primary selection");
  if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
    drvFail("SDL_InitSubSystem");
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
  printf("has %d", SDL_HasClipboardText());
  printf(" primary %d", SDL_HasPrimarySelectionText());
  drvResult("set", SDL_SetClipboardText("clip \xc3\xa9 board"));
  text = SDL_GetClipboardText();
  printf(" has %d [%s]", SDL_HasClipboardText(), text);
  SDL_free(text);
  drvResult("primary", SDL_SetPrimarySelectionText("primary"));
  text = SDL_GetPrimarySelectionText();
  printf(" has %d [%s]", SDL_HasPrimarySelectionText(), text);
  SDL_free(text);
  drvResult("primary empty", SDL_SetPrimarySelectionText(""));
  printf(" has %d", SDL_HasPrimarySelectionText());
  drvResult("empty", SDL_SetClipboardText(""));
  text = SDL_GetClipboardText();
  printf(" has %d [%s]\n", SDL_HasClipboardText(), text);
  SDL_free(text);
  drvResult("data", SDL_SetClipboardData(drvClipboardData, drvClipboardCleanup, &calls, mimeTypes, 2));
  types = SDL_GetClipboardMimeTypes(&typeCount);
  printf(" types %d:", (int)typeCount);
  for (i = 0; i < typeCount; i++)
    printf(" [%s]", types[i]);
  SDL_free(types);
  printf(" has %d %d", SDL_HasClipboardData("application/x-kpp-harness"), SDL_HasClipboardData("image/png"));
  data = SDL_GetClipboardData("application/x-kpp-harness", &size);
  printf(" [%.*s] %d", (int)size, data ? (const char*)data : "", (int)size);
  SDL_free(data);
  text = SDL_GetClipboardText();
  printf(" text [%s]", drvText(text));
  SDL_free(text);
  data = SDL_GetClipboardData("image/png", &size);
  printf(" png %d %d\n", data != NULL, (int)size);
  SDL_free(data);
  drvResult("clear", SDL_ClearClipboardData());
  printf(" has %d %d\n", SDL_HasClipboardData("application/x-kpp-harness"), SDL_HasClipboardText());
  drvDrainEvents("clipboard events");
  SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

/* ---- the software renderer, drawing into a surface and into a window ---- */

static void drvPrintRendered(SDL_Renderer* renderer, const char* what)
{
  SDL_Surface* pixels = SDL_RenderReadPixels(renderer, NULL);
  printf("%s %016llx", what, drvSurfaceHash(pixels));
  if (pixels)
    printf(" %s %dx%d", drvFormatName(pixels->format), pixels->w, pixels->h);
  else
  {
    printf(" [%s]", drvError());
    SDL_ClearError();
  }
  printf("\n");
  SDL_DestroySurface(pixels);
}

/* A coordinate in quarters, inside the target and around it (SDL takes floats to ints: none far from the target) */
static float drvCoordinate(int size) { return (float)drvBetween(-40, size * 4 + 40) / 4.0f; }

static const SDL_BlendMode drvBlendModes[] = {SDL_BLENDMODE_NONE, SDL_BLENDMODE_BLEND, SDL_BLENDMODE_BLEND_PREMULTIPLIED,
                                              SDL_BLENDMODE_ADD, SDL_BLENDMODE_ADD_PREMULTIPLIED, SDL_BLENDMODE_MOD,
                                              SDL_BLENDMODE_MUL};

static void drvDrawPrimitives(SDL_Renderer* renderer, int w, int h)
{
  SDL_FPoint points[24];
  SDL_FRect rects[6];
  char label[64];
  Uint8 color[4];
  size_t mode;
  int i;
  for (mode = 0; mode < sizeof(drvBlendModes) / sizeof(drvBlendModes[0]); mode++)
  {
    SDL_SetRenderDrawBlendMode(renderer, drvBlendModes[mode]);
    color[0] = (Uint8)drvBelow(256); /* (one call a statement: C leaves the order of a call's arguments open) */
    color[1] = (Uint8)drvBelow(256);
    color[2] = (Uint8)drvBelow(256);
    color[3] = (Uint8)drvBelow(256);
    SDL_SetRenderDrawColor(renderer, color[0], color[1], color[2], color[3]);
    for (i = 0; i < 24; i++)
    {
      points[i].x = drvCoordinate(w);
      points[i].y = drvCoordinate(h);
    }
    for (i = 0; i < 6; i++)
    {
      rects[i].x = drvCoordinate(w);
      rects[i].y = drvCoordinate(h);
      rects[i].w = (float)drvBetween(0, w * 2) / 4.0f;
      rects[i].h = (float)drvBetween(0, h * 2) / 4.0f;
    }
    SDL_RenderPoints(renderer, points, 24);
    SDL_RenderLine(renderer, points[0].x, points[0].y, points[1].x, points[1].y);
    SDL_RenderLine(renderer, 0.0f, (float)h / 2, (float)w, (float)h / 2);
    SDL_RenderLine(renderer, (float)w / 3, -5.0f, (float)w / 3, (float)h + 5);
    SDL_RenderLines(renderer, points + 2, 8);
    SDL_RenderRects(renderer, rects, 3);
    SDL_RenderFillRects(renderer, rects + 3, 3);
    SDL_RenderRect(renderer, NULL);
    SDL_SetRenderDrawColorFloat(renderer, 0.25f, 0.5f, 1.5f, 0.75f);
    SDL_RenderPoint(renderer, (float)w - 1, (float)h - 1);
    SDL_RenderFillRect(renderer, &rects[0]);
    SDL_snprintf(label, sizeof(label), "blend %x", (unsigned int)drvBlendModes[mode]);
    drvPrintRendered(renderer, label);
  }
}

static void drvDrawGeometry(SDL_Renderer* renderer, SDL_Texture* texture, int w, int h)
{
  SDL_Vertex vertices[12];
  int indices[18];
  Uint8 smallIndices[6] = {0, 1, 2, 2, 3, 0};
  float xy[8] = {5.5f, 4.0f, 60.0f, 9.25f, 50.0f, 70.0f, 2.0f, 40.0f};
  SDL_FColor colors[4] = {{1, 0, 0, 1}, {0, 1, 0, 0.5f}, {0, 0, 1, 1}, {1, 1, 1, 0.25f}};
  float uv[8] = {0, 0, 2.5f, 0, 2.5f, 1.5f, 0, 1.5f};
  int pair = (int)(2 * sizeof(float)), i;
  for (i = 0; i < 12; i++)
  {
    vertices[i].position.x = drvCoordinate(w);
    vertices[i].position.y = drvCoordinate(h);
    vertices[i].color.r = (float)drvBelow(256) / 255.0f;
    vertices[i].color.g = (float)drvBelow(256) / 255.0f;
    vertices[i].color.b = (float)drvBelow(256) / 255.0f;
    vertices[i].color.a = (float)drvBelow(256) / 255.0f;
    vertices[i].tex_coord.x = (float)drvBelow(9) / 8.0f;
    vertices[i].tex_coord.y = (float)drvBelow(9) / 8.0f;
  }
  for (i = 0; i < 18; i++)
    indices[i] = (int)drvBelow(12);
  SDL_SetRenderDrawColor(renderer, 20, 30, 40, 255);
  SDL_RenderClear(renderer);
  printf("geometry %d", SDL_RenderGeometry(renderer, NULL, vertices, 6, NULL, 0));
  printf(" indexed %d", SDL_RenderGeometry(renderer, NULL, vertices, 12, indices, 18));
  printf(" textured %d", SDL_RenderGeometry(renderer, texture, vertices + 6, 6, NULL, 0));
  printf(" not a multiple of 3 %d", SDL_RenderGeometry(renderer, NULL, vertices, 4, NULL, 0));
  printf(" [%s]\n", drvError());
  SDL_ClearError();
  drvPrintRendered(renderer, "geometry");
  printf("raw %d",
         SDL_RenderGeometryRaw(renderer, NULL, xy, pair, colors, (int)sizeof(SDL_FColor), NULL, 0, 4, smallIndices, 6, 1));
  printf(" wrap %d", SDL_SetRenderTextureAddressMode(renderer, SDL_TEXTURE_ADDRESS_WRAP, SDL_TEXTURE_ADDRESS_CLAMP));
  printf(" textured %d\n",
         SDL_RenderGeometryRaw(renderer, texture, xy, pair, colors, (int)sizeof(SDL_FColor), uv, pair, 4, smallIndices, 6, 1));
  SDL_SetRenderTextureAddressMode(renderer, SDL_TEXTURE_ADDRESS_AUTO, SDL_TEXTURE_ADDRESS_AUTO);
  drvPrintRendered(renderer, "raw geometry");
  /* (one axis automatic, which SDL wraps where the coordinates leave 0..1 on it, beside one set to clamp) */
  printf("auto and clamp %d", SDL_SetRenderTextureAddressMode(renderer, SDL_TEXTURE_ADDRESS_AUTO, SDL_TEXTURE_ADDRESS_CLAMP));
  printf(" textured %d\n",
         SDL_RenderGeometryRaw(renderer, texture, xy, pair, colors, (int)sizeof(SDL_FColor), uv, pair, 4, smallIndices, 6, 1));
  drvPrintRendered(renderer, "auto and clamp");
  printf("clamp and auto %d", SDL_SetRenderTextureAddressMode(renderer, SDL_TEXTURE_ADDRESS_CLAMP, SDL_TEXTURE_ADDRESS_AUTO));
  printf(" textured %d\n",
         SDL_RenderGeometryRaw(renderer, texture, xy, pair, colors, (int)sizeof(SDL_FColor), uv, pair, 4, smallIndices, 6, 1));
  SDL_SetRenderTextureAddressMode(renderer, SDL_TEXTURE_ADDRESS_AUTO, SDL_TEXTURE_ADDRESS_AUTO);
  drvPrintRendered(renderer, "clamp and auto");
}

static void drvDrawTextures(SDL_Renderer* renderer, SDL_Texture* texture)
{
  static const SDL_ScaleMode scaleModes[] = {SDL_SCALEMODE_NEAREST, SDL_SCALEMODE_LINEAR, SDL_SCALEMODE_PIXELART};
  SDL_FRect source = {3.0f, 2.0f, 30.0f, 19.0f}, place;
  SDL_FPoint center = {10.0f, 5.0f}, origin = {20.0f, 10.0f}, right = {90.0f, 30.0f}, down = {5.0f, 80.0f};
  char label[64];
  size_t mode, scale;
  for (mode = 0; mode < sizeof(drvBlendModes) / sizeof(drvBlendModes[0]); mode++)
    for (scale = 0; scale < sizeof(scaleModes) / sizeof(scaleModes[0]); scale++)
    {
      SDL_SetRenderDrawColor(renderer, 90, 60, 30, 200);
      SDL_RenderClear(renderer);
      SDL_SetTextureBlendMode(texture, drvBlendModes[mode]);
      SDL_SetTextureScaleMode(texture, scaleModes[scale]);
      SDL_SetTextureColorMod(texture, (Uint8)(255 - mode * 20), 200, (Uint8)(100 + scale * 50));
      SDL_SetTextureAlphaMod(texture, (Uint8)(255 - scale * 60));
      place.x = 4.25f;
      place.y = 3.5f;
      place.w = 70.0f;
      place.h = 41.0f;
      SDL_RenderTexture(renderer, texture, NULL, &place);
      place.x = 80.0f;
      place.w = 21.0f;
      place.h = 13.0f;
      SDL_RenderTexture(renderer, texture, &source, &place);
      place.y = 60.0f;
      place.w = 50.0f;
      place.h = 35.0f;
      SDL_RenderTextureRotated(renderer, texture, &source, &place, 30.0 + (double)mode * 45.0, &center,
                               (SDL_FlipMode)(scale % 3));
      SDL_RenderTextureRotated(renderer, texture, NULL, &place, 0.0, NULL, SDL_FLIP_HORIZONTAL);
      SDL_snprintf(label, sizeof(label), "texture blend %x scale %d", (unsigned int)drvBlendModes[mode], (int)scaleModes[scale]);
      drvPrintRendered(renderer, label);
    }
  SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
  SDL_SetTextureColorMod(texture, 255, 255, 255);
  SDL_SetTextureAlphaMod(texture, 255);
  SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR);
  SDL_RenderClear(renderer);
  printf("affine %d", SDL_RenderTextureAffine(renderer, texture, &source, &origin, &right, &down));
  place.x = 2.0f;
  place.y = 70.0f;
  place.w = 150.0f;
  place.h = 45.0f;
  printf(" tiled %d", SDL_RenderTextureTiled(renderer, texture, &source, 1.5f, &place));
  place.x = 100.0f;
  place.y = 5.0f;
  place.w = 55.0f;
  place.h = 60.0f;
  printf(" nine grid %d", SDL_RenderTexture9Grid(renderer, texture, NULL, 4.0f, 5.0f, 6.0f, 7.0f, 1.0f, &place));
  place.y = 2.0f;
  place.x = 60.0f;
  printf(" tiled nine grid %d\n",
         SDL_RenderTexture9GridTiled(renderer, texture, &source, 5.0f, 4.0f, 3.0f, 6.0f, 2.0f, &place, 1.0f));
  drvPrintRendered(renderer, "affine, tiled, nine grid");
}

static void drvFillStreaming(SDL_Texture* texture, int w, int h)
{
  void* pixels = NULL;
  SDL_Surface* surface = NULL;
  SDL_Rect part = {5, 3, 10, 7};
  Uint32 update[70];
  int pitch = 0, x, y;
  printf("lock %d", SDL_LockTexture(texture, NULL, &pixels, &pitch));
  for (y = 0; y < h; y++)
    for (x = 0; x < w; x++)
      ((Uint32*)((Uint8*)pixels + y * pitch))[x] = 0xFF000000u | (Uint32)(x * 8) << 16 | (Uint32)(y * 8) << 8 |
                                                   (Uint32)((x ^ y) * 8);
  SDL_UnlockTexture(texture);
  for (x = 0; x < 70; x++)
    update[x] = 0x80FF8040u + (Uint32)x;
  printf(" update %d", SDL_UpdateTexture(texture, &part, update, 10 * 4));
  printf(" to surface %d", SDL_LockTextureToSurface(texture, &part, &surface));
  if (surface)
  {
    printf(" %dx%d %s", surface->w, surface->h, drvFormatName(surface->format));
    SDL_FillSurfaceRect(surface, NULL, 0x40102030u);
  }
  SDL_UnlockTexture(texture);
  printf("\n");
}

static void testRenderer(void)
{
  SDL_Surface* target;
  SDL_Surface* picture;
  SDL_Renderer* renderer;
  SDL_Texture* texture;
  SDL_Texture* streaming;
  SDL_Texture* yuv;
  SDL_Texture* nv;
  SDL_Texture* indexed;
  SDL_Texture* drawn;
  SDL_Palette* palette;
  SDL_PropertiesID props;
  Uint8 planes[3][32 * 24];
  Uint8 indices[16 * 16];
  SDL_Rect viewport = {10, 8, 100, 70}, clip = {20, 10, 50, 40}, got = {0, 0, 0, 0};
  SDL_FRect rect = {5.0f, 5.0f, 60.0f, 30.0f}, logical = {0, 0, 0, 0};
  SDL_RendererLogicalPresentation presentation = SDL_LOGICAL_PRESENTATION_DISABLED;
  float sx = 0, sy = 0, wx = 0, wy = 0, tw = 0, th = 0;
  int w = 0, h = 0, i;
  drvSection("the software renderer into a surface");
  printf("render drivers");
  for (i = 0; i < SDL_GetNumRenderDrivers(); i++)
    printf(" %s", SDL_GetRenderDriver(i));
  printf("\n");
  target = SDL_CreateSurface(160, 120, SDL_PIXELFORMAT_XRGB8888);
  renderer = SDL_CreateSoftwareRenderer(target);
  if (!renderer)
    drvFail("SDL_CreateSoftwareRenderer");
  SDL_GetRenderOutputSize(renderer, &w, &h);
  printf("renderer [%s] output %d %d\n", SDL_GetRendererName(renderer), w, h);
  SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
  SDL_RenderClear(renderer);
  drvDrawPrimitives(renderer, w, h);
  picture = drvPicture(37, 23);
  texture = SDL_CreateTextureFromSurface(renderer, picture);
  SDL_DestroySurface(picture);
  SDL_GetTextureSize(texture, &tw, &th);
  props = SDL_GetTextureProperties(texture);
  printf("texture %s %08x %08x", drvFormatName((SDL_PixelFormat)SDL_GetNumberProperty(props, SDL_PROP_TEXTURE_FORMAT_NUMBER, 0)),
         drvFloatBits(tw), drvFloatBits(th));
  printf(" access %d\n", (int)SDL_GetNumberProperty(props, SDL_PROP_TEXTURE_ACCESS_NUMBER, -1));
  drvDrawGeometry(renderer, texture, w, h);
  drvDrawTextures(renderer, texture);
  streaming = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 32, 32);
  drvFillStreaming(streaming, 32, 32);
  SDL_RenderClear(renderer);
  SDL_RenderTexture(renderer, streaming, NULL, NULL);
  drvPrintRendered(renderer, "streaming");
  yuv = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_IYUV, SDL_TEXTUREACCESS_STREAMING, 32, 24);
  for (i = 0; i < 32 * 24; i++)
  {
    planes[0][i] = (Uint8)(16 + (i * 7) % 220);
    planes[1][i] = (Uint8)(128 + (i % 16) * 6 - 48);
    planes[2][i] = (Uint8)(200 - (i % 23) * 5);
  }
  printf("yuv %d", SDL_UpdateYUVTexture(yuv, NULL, planes[0], 32, planes[1], 16, planes[2], 16));
  nv = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_NV12, SDL_TEXTUREACCESS_STREAMING, 32, 24);
  printf(" nv %d\n", SDL_UpdateNVTexture(nv, NULL, planes[0], 32, planes[2], 32));
  SDL_RenderClear(renderer);
  rect.x = 0;
  rect.y = 0;
  rect.w = 64;
  rect.h = 48;
  SDL_RenderTexture(renderer, yuv, NULL, &rect);
  rect.x = 70;
  rect.w = 32;
  rect.h = 24;
  SDL_RenderTexture(renderer, nv, NULL, &rect);
  drvPrintRendered(renderer, "yuv and nv");
  indexed = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_INDEX8, SDL_TEXTUREACCESS_STATIC, 16, 16);
  palette = drvPalette(256);
  printf("indexed %d", indexed != NULL);
  printf(" palette %d", SDL_SetTexturePalette(indexed, palette));
  for (i = 0; i < 16 * 16; i++)
    indices[i] = (Uint8)(i * 13);
  printf(" update %d\n", SDL_UpdateTexture(indexed, NULL, indices, 16));
  SDL_DestroyPalette(palette);
  SDL_RenderClear(renderer);
  SDL_RenderTexture(renderer, indexed, NULL, NULL);
  drvPrintRendered(renderer, "indexed");
  drawn = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, 64, 48);
  printf("target %d", SDL_SetRenderTarget(renderer, drawn));
  printf(" current %d", SDL_GetRenderTarget(renderer) == drawn);
  SDL_SetRenderDrawColor(renderer, 255, 0, 0, 128);
  SDL_RenderClear(renderer);
  SDL_RenderTexture(renderer, texture, NULL, NULL);
  SDL_RenderDebugText(renderer, 1, 1, "kpp");
  SDL_GetCurrentRenderOutputSize(renderer, &w, &h);
  printf(" output %d %d\n", w, h);
  drvPrintRendered(renderer, "into the target");
  SDL_SetRenderTarget(renderer, NULL);
  SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
  SDL_RenderClear(renderer);
  SDL_RenderTextureRotated(renderer, drawn, NULL, NULL, 90.0, NULL, SDL_FLIP_VERTICAL);
  drvPrintRendered(renderer, "the target drawn");
  printf("viewport %d", SDL_SetRenderViewport(renderer, &viewport));
  printf(" clip %d", SDL_SetRenderClipRect(renderer, &clip));
  printf(" scale %d", SDL_SetRenderScale(renderer, 2.0f, 1.5f));
  SDL_GetRenderViewport(renderer, &got);
  printf(" %d %d %d %d", got.x, got.y, got.w, got.h);
  SDL_GetRenderClipRect(renderer, &got);
  printf(" %d %d %d %d enabled %d set %d", got.x, got.y, got.w, got.h, SDL_RenderClipEnabled(renderer),
         SDL_RenderViewportSet(renderer));
  SDL_GetRenderScale(renderer, &sx, &sy);
  printf(" %08x %08x\n", drvFloatBits(sx), drvFloatBits(sy));
  SDL_SetRenderDrawColor(renderer, 0, 200, 100, 255);
  SDL_RenderFillRect(renderer, NULL);
  SDL_SetRenderDrawColor(renderer, 250, 250, 0, 255);
  rect.x = 5;
  rect.y = 5;
  rect.w = 60;
  rect.h = 30;
  SDL_RenderRect(renderer, &rect);
  SDL_RenderLine(renderer, -10, -10, 200, 150);
  SDL_RenderTexture(renderer, texture, NULL, &rect);
  SDL_RenderDebugText(renderer, 0, 0, "clipped");
  SDL_SetRenderClipRect(renderer, NULL);
  SDL_SetRenderViewport(renderer, NULL);
  SDL_SetRenderScale(renderer, 1.0f, 1.0f);
  drvPrintRendered(renderer, "viewport, clip and scale");
  SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
  SDL_RenderClear(renderer);
  SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
  printf("debug text %d", SDL_RenderDebugText(renderer, 2, 2, "kpp harness 0123456789 !\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~"));
  printf(" %d", SDL_RenderDebugText(renderer, 3.5f, 14.25f, "\xc3\xa9t\xc3\xa9 \xe2\x82\xac \x01 \xf0\x9f\x98\x80"));
  printf(" %d", SDL_RenderDebugTextFormat(renderer, 0, 30, "%d %s %.2f", 42, "formatted", 2.5));
  printf(" color scale %d\n", SDL_SetRenderColorScale(renderer, 0.5f));
  SDL_RenderDebugText(renderer, 0, 40, "half bright");
  SDL_SetRenderColorScale(renderer, 1.0f);
  drvPrintRendered(renderer, "debug text");
  for (i = SDL_LOGICAL_PRESENTATION_DISABLED; i <= SDL_LOGICAL_PRESENTATION_INTEGER_SCALE; i++)
  {
    printf("logical %d %d", i, SDL_SetRenderLogicalPresentation(renderer, 50, 45, (SDL_RendererLogicalPresentation)i));
    SDL_GetRenderLogicalPresentation(renderer, &w, &h, &presentation);
    SDL_GetRenderLogicalPresentationRect(renderer, &logical);
    printf(" %d %d %d rect %08x %08x %08x %08x", w, h, presentation, drvFloatBits(logical.x), drvFloatBits(logical.y),
           drvFloatBits(logical.w), drvFloatBits(logical.h));
    SDL_RenderCoordinatesFromWindow(renderer, 100.0f, 60.0f, &sx, &sy);
    SDL_RenderCoordinatesToWindow(renderer, 10.0f, 20.0f, &wx, &wy);
    printf(" from %08x %08x to %08x %08x\n", drvFloatBits(sx), drvFloatBits(sy), drvFloatBits(wx), drvFloatBits(wy));
    SDL_SetRenderDrawColor(renderer, 0, 0, 80, 255);
    SDL_RenderClear(renderer);
    SDL_SetRenderDrawColor(renderer, 255, 128, 0, 255);
    SDL_RenderLine(renderer, 0, 0, 49, 44);
    SDL_RenderTexture(renderer, texture, NULL, NULL);
    SDL_RenderPresent(renderer);
    /* (the whole surface read, not the logical part: an overscan's is larger than it) */
    SDL_SetRenderLogicalPresentation(renderer, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED);
    drvPrintRendered(renderer, "  presented");
  }
  printf("surface after present %016llx\n", drvSurfaceHash(target));
  SDL_DestroyTexture(drawn);
  SDL_DestroyTexture(indexed);
  SDL_DestroyTexture(nv);
  SDL_DestroyTexture(yuv);
  SDL_DestroyTexture(streaming);
  SDL_DestroyTexture(texture);
  SDL_DestroyRenderer(renderer);
  SDL_DestroySurface(target);
}

static void testWindowRenderer(void)
{
  SDL_Window* window = NULL;
  SDL_Renderer* renderer = NULL;
  SDL_Texture* texture;
  SDL_Surface* picture;
  SDL_Event event;
  char text[200];
  int w = 0, h = 0, vsync = -5;
  drvSection("the software renderer into a window");
  SDL_SetHint(SDL_HINT_RENDER_DRIVER, SDL_SOFTWARE_RENDERER);
  if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
    drvFail("SDL_InitSubSystem");
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
  printf("created %d", SDL_CreateWindowAndRenderer("rendered", 200, 150, SDL_WINDOW_RESIZABLE, &window, &renderer));
  printf(" [%s] window %d", renderer ? SDL_GetRendererName(renderer) : "(none)", SDL_GetRenderWindow(renderer) == window);
  printf(" renderer %d", SDL_GetRenderer(window) == renderer);
  SDL_GetRenderOutputSize(renderer, &w, &h);
  printf(" output %d %d", w, h);
  printf(" vsync %d", SDL_GetRenderVSync(renderer, &vsync));
  printf(" %d\n", vsync);
  picture = drvPicture(40, 30);
  texture = SDL_CreateTextureFromSurface(renderer, picture);
  SDL_DestroySurface(picture);
  SDL_SetRenderDrawColor(renderer, 10, 20, 30, 255);
  SDL_RenderClear(renderer);
  SDL_RenderTexture(renderer, texture, NULL, NULL);
  SDL_RenderDebugText(renderer, 4, 4, "window");
  drvPrintRendered(renderer, "drawn");
  printf("present %d\n", SDL_RenderPresent(renderer));
  drvResult("resize", SDL_SetWindowSize(window, 120, 90));
  SDL_GetRenderOutputSize(renderer, &w, &h);
  printf(" output %d %d\n", w, h);
  drvDrainEvents("resized");
  SDL_SetRenderLogicalPresentation(renderer, 100, 100, SDL_LOGICAL_PRESENTATION_LETTERBOX);
  SDL_SetRenderDrawColor(renderer, 10, 20, 30, 255);
  SDL_RenderClear(renderer);
  SDL_RenderTexture(renderer, texture, NULL, NULL);
  drvPrintRendered(renderer, "letterboxed");
  printf("present %d\n", SDL_RenderPresent(renderer));
  SDL_zero(event);
  event.type = SDL_EVENT_MOUSE_MOTION;
  event.motion.windowID = SDL_GetWindowID(window);
  event.motion.x = 60.0f;
  event.motion.y = 45.0f;
  event.motion.xrel = 4.0f;
  event.motion.yrel = -2.0f;
  printf("converted %d", SDL_ConvertEventToRenderCoordinates(renderer, &event));
  SDL_GetEventDescription(&event, text, sizeof(text));
  printf(" [%s]\n", text);
  SDL_DestroyTexture(texture);
  SDL_DestroyRenderer(renderer);
  SDL_DestroyWindow(window);
  drvDrainEvents("destroyed");
  SDL_QuitSubSystem(SDL_INIT_VIDEO);
  SDL_ResetHint(SDL_HINT_RENDER_DRIVER);
}

/* ---- threads, their locks and atomics (what any interleaving gives the same: sums, counts, the last value) ---- */

typedef struct DrvShared
{
  SDL_AtomicInt counter;
  SDL_AtomicU32 bits;
  SDL_Mutex* mutex;
  SDL_Condition* condition;
  SDL_Semaphore* filled;
  SDL_Semaphore* free;
  SDL_RWLock* rwlock;
  SDL_SpinLock spin;
  long long locked;
  long long spun;
  int ring[8];
  int written;
  int read;
  int turn;
  int rounds;
  int readers;
} DrvShared;

static DrvShared drvShared;
static SDL_TLSID drvSlot;
static SDL_AtomicInt drvDestroyed;

static void SDLCALL drvSlotDestroyed(void* value)
{
  SDL_AddAtomicInt(&drvDestroyed, (int)(intptr_t)value);
}

static int SDLCALL drvCountingThread(void* data)
{
  int index = (int)(intptr_t)data, i;
  SDL_SetTLS(&drvSlot, (void*)(intptr_t)(index + 1), drvSlotDestroyed);
  for (i = 0; i < 20000; i++)
  {
    SDL_AddAtomicInt(&drvShared.counter, index + 1);
    SDL_AddAtomicU32(&drvShared.bits, 3);
    SDL_LockMutex(drvShared.mutex);
    drvShared.locked += i % 7;
    SDL_UnlockMutex(drvShared.mutex);
    SDL_LockSpinlock(&drvShared.spin);
    drvShared.spun += index;
    SDL_UnlockSpinlock(&drvShared.spin);
  }
  return (int)(intptr_t)SDL_GetTLS(&drvSlot) * 100 + index;
}

/* a producer and a consumer passing numbers through a ring of 8, counted by two semaphores */
static int SDLCALL drvProducer(void* data)
{
  int count = (int)(intptr_t)data, i;
  for (i = 1; i <= count; i++)
  {
    SDL_WaitSemaphore(drvShared.free);
    drvShared.ring[drvShared.written++ % 8] = i * i % 1009;
    SDL_SignalSemaphore(drvShared.filled);
  }
  return 0;
}

static int SDLCALL drvConsumer(void* data)
{
  int count = (int)(intptr_t)data, sum = 0, i;
  for (i = 0; i < count; i++)
  {
    SDL_WaitSemaphore(drvShared.filled);
    sum = (sum * 31 + drvShared.ring[drvShared.read++ % 8]) % 1000003;
    SDL_SignalSemaphore(drvShared.free);
  }
  return sum;
}

/* two threads taking turns through a condition */
static int SDLCALL drvTurns(void* data)
{
  int me = (int)(intptr_t)data, i;
  for (i = 0; i < 500; i++)
  {
    SDL_LockMutex(drvShared.mutex);
    while (drvShared.turn != me)
      SDL_WaitCondition(drvShared.condition, drvShared.mutex);
    drvShared.rounds = drvShared.rounds * 3 + me + 1;
    drvShared.rounds %= 1000003;
    drvShared.turn = 1 - me;
    SDL_BroadcastCondition(drvShared.condition);
    SDL_UnlockMutex(drvShared.mutex);
  }
  return me;
}

static int SDLCALL drvReader(void* data)
{
  int seen = 0, i;
  (void)data;
  for (i = 0; i < 2000; i++)
  {
    SDL_LockRWLockForReading(drvShared.rwlock);
    seen += drvShared.readers >= 0;
    SDL_UnlockRWLock(drvShared.rwlock);
    if (i % 100 == 0)
    {
      SDL_LockRWLockForWriting(drvShared.rwlock);
      drvShared.readers++;
      SDL_UnlockRWLock(drvShared.rwlock);
    }
  }
  return seen;
}

static int SDLCALL drvDetached(void* data)
{
  SDL_SignalSemaphore((SDL_Semaphore*)data);
  return 0;
}

static void testThreads(void)
{
  SDL_Thread* threads[4];
  SDL_Thread* pair[2];
  SDL_Semaphore* done;
  SDL_InitState state;
  void* pointer = NULL;
  char name[32];
  int status = -1, i;
  drvSection("threads, mutexes, conditions, semaphores, read-write locks, spin locks, atomics and thread-local storage");
  SDL_zero(drvShared);
  drvShared.mutex = SDL_CreateMutex();
  drvShared.condition = SDL_CreateCondition();
  drvShared.filled = SDL_CreateSemaphore(0);
  drvShared.free = SDL_CreateSemaphore(8);
  drvShared.rwlock = SDL_CreateRWLock();
  SDL_SetAtomicInt(&drvDestroyed, 0);
  for (i = 0; i < 4; i++)
  {
    SDL_snprintf(name, sizeof(name), "counter %d", i);
    threads[i] = SDL_CreateThread(drvCountingThread, name, (void*)(intptr_t)i);
  }
  printf("names");
  for (i = 0; i < 4; i++)
    printf(" [%s]", SDL_GetThreadName(threads[i]));
  printf(" ids %d %d\n", SDL_GetThreadID(threads[0]) != SDL_GetThreadID(threads[1]),
         SDL_GetCurrentThreadID() != SDL_GetThreadID(threads[2]));
  printf("statuses");
  for (i = 0; i < 4; i++)
  {
    SDL_WaitThread(threads[i], &status);
    printf(" %d", status);
  }
  printf(" counter %d bits %u locked %lld spun %lld destroyed %d\n", SDL_GetAtomicInt(&drvShared.counter),
         SDL_GetAtomicU32(&drvShared.bits), drvShared.locked, drvShared.spun, SDL_GetAtomicInt(&drvDestroyed));
  pair[0] = SDL_CreateThread(drvProducer, "producer", (void*)(intptr_t)5000);
  pair[1] = SDL_CreateThread(drvConsumer, "consumer", (void*)(intptr_t)5000);
  SDL_WaitThread(pair[0], &status);
  SDL_WaitThread(pair[1], &status);
  printf("consumed %d free %u filled %u\n", status, SDL_GetSemaphoreValue(drvShared.free),
         SDL_GetSemaphoreValue(drvShared.filled));
  pair[0] = SDL_CreateThread(drvTurns, "even", (void*)(intptr_t)0);
  pair[1] = SDL_CreateThread(drvTurns, "odd", (void*)(intptr_t)1);
  SDL_WaitThread(pair[0], &status);
  printf("turns %d", status);
  SDL_WaitThread(pair[1], &status);
  printf(" %d rounds %d\n", status, drvShared.rounds);
  for (i = 0; i < 3; i++)
    threads[i] = SDL_CreateThread(drvReader, "reader", NULL);
  printf("readers");
  for (i = 0; i < 3; i++)
  {
    SDL_WaitThread(threads[i], &status);
    printf(" %d", status);
  }
  printf(" writes %d\n", drvShared.readers);
  printf("try lock %d", SDL_TryLockMutex(drvShared.mutex));
  SDL_UnlockMutex(drvShared.mutex);
  printf(" read %d", SDL_TryLockRWLockForReading(drvShared.rwlock));
  printf(" write while read %d", SDL_TryLockRWLockForWriting(drvShared.rwlock));
  SDL_UnlockRWLock(drvShared.rwlock);
  printf(" spin %d", SDL_TryLockSpinlock(&drvShared.spin));
  printf(" again %d", SDL_TryLockSpinlock(&drvShared.spin));
  SDL_UnlockSpinlock(&drvShared.spin);
  printf(" semaphore %d", SDL_TryWaitSemaphore(drvShared.filled));
  printf(" timeout %d\n", SDL_WaitSemaphoreTimeout(drvShared.filled, 1));
  done = SDL_CreateSemaphore(0);
  SDL_DetachThread(SDL_CreateThread(drvDetached, "detached", done));
  SDL_WaitSemaphore(done);
  SDL_DestroySemaphore(done);
  printf("detached ran; null thread [%s]", drvText(SDL_GetThreadName(NULL)));
  printf(" cas %d", SDL_CompareAndSwapAtomicInt(&drvShared.counter, 5, 6));
  printf(" %d", SDL_CompareAndSwapAtomicInt(&drvShared.counter, SDL_GetAtomicInt(&drvShared.counter), -7));
  printf(" set %d", SDL_SetAtomicInt(&drvShared.counter, 40));
  printf(" add %d", SDL_AddAtomicInt(&drvShared.counter, 2));
  printf(" now %d", SDL_GetAtomicInt(&drvShared.counter));
  printf(" u32 %u", SDL_AddAtomicU32(&drvShared.bits, -1));
  printf(" %d", SDL_CompareAndSwapAtomicU32(&drvShared.bits, 0xFFFFFFFFu, 1));
  printf(" %u", SDL_SetAtomicU32(&drvShared.bits, 0xFFFFFFFFu));
  printf(" %u", SDL_AddAtomicU32(&drvShared.bits, 1));
  printf(" %u", SDL_GetAtomicU32(&drvShared.bits));
  printf(" pointer %d", SDL_CompareAndSwapAtomicPointer(&pointer, NULL, &status));
  printf(" %d", SDL_SetAtomicPointer(&pointer, &i) == &status);
  printf(" %d\n", SDL_GetAtomicPointer(&pointer) == &i);
  SDL_zero(state);
  printf("init state %d", SDL_ShouldInit(&state));
  SDL_SetInitialized(&state, true);
  printf(" %d %d", SDL_ShouldInit(&state), SDL_ShouldQuit(&state));
  SDL_SetInitialized(&state, false);
  printf(" %d\n", SDL_ShouldQuit(&state));
  SDL_SetTLS(&drvSlot, (void*)(intptr_t)1000, drvSlotDestroyed);
  printf("main thread's slot %d", (int)(intptr_t)SDL_GetTLS(&drvSlot));
  SDL_CleanupTLS();
  printf(" after cleanup %d destroyed %d\n", (int)(intptr_t)SDL_GetTLS(&drvSlot), SDL_GetAtomicInt(&drvDestroyed));
  SDL_DestroyRWLock(drvShared.rwlock);
  SDL_DestroySemaphore(drvShared.free);
  SDL_DestroySemaphore(drvShared.filled);
  SDL_DestroyCondition(drvShared.condition);
  SDL_DestroyMutex(drvShared.mutex);
}

/* ---- the log: priorities, categories, prefixes and the output function, and SDL's events logged through it ---- */

static void SDLCALL drvLogOutput(void* userdata, int category, SDL_LogPriority priority, const char* message)
{
  int* count = (int*)userdata;
  size_t length = strlen(message);
  ++*count;
  if (length > 100)
    printf("  log %d %d (%d bytes %016llx)\n", category, priority, (int)length, drvHash(DRV_FNV, message, length));
  else
    printf("  log %d %d [%s]\n", category, priority, message);
}

static void drvLogEach(int category)
{
  SDL_LogTrace(category, "trace %d", category);
  SDL_LogVerbose(category, "verbose %d", category);
  SDL_LogDebug(category, "debug %d", category);
  SDL_LogInfo(category, "info %d", category);
  SDL_LogWarn(category, "warn %d", category);
  SDL_LogError(category, "error %d", category);
  SDL_LogCritical(category, "critical %d", category);
}

static void drvLogV(int category, const char* format, ...)
{
  va_list ap;
  va_start(ap, format);
  SDL_LogMessageV(category, SDL_LOG_PRIORITY_WARN, format, ap);
  va_end(ap);
}

static void testLog(void)
{
  SDL_LogOutputFunction previous = NULL;
  SDL_LogOutputFunction current = NULL;
  void* previousData = NULL;
  void* currentData = NULL;
  char* longText;
  SDL_Event event;
  int count = 0, polled = 0, category;
  drvSection("log");
  SDL_GetLogOutputFunction(&previous, &previousData);
  printf("default %d\n", previous == SDL_GetDefaultLogOutputFunction());
  SDL_SetLogOutputFunction(drvLogOutput, &count);
  SDL_GetLogOutputFunction(&current, &currentData);
  printf("ours %d %d\n", current == drvLogOutput, currentData == &count);
  printf("priorities");
  for (category = 0; category <= SDL_LOG_CATEGORY_CUSTOM + 1; category++)
    printf(" %d", SDL_GetLogPriority(category));
  printf("\n");
  SDL_Log("plain %s %d", "log", 1);
  for (category = SDL_LOG_CATEGORY_APPLICATION; category <= SDL_LOG_CATEGORY_TEST; category += 3)
    drvLogEach(category);
  SDL_SetLogPriority(SDL_LOG_CATEGORY_AUDIO, SDL_LOG_PRIORITY_TRACE);
  SDL_SetLogPriority(SDL_LOG_CATEGORY_APPLICATION, SDL_LOG_PRIORITY_CRITICAL);
  drvLogEach(SDL_LOG_CATEGORY_AUDIO);
  drvLogEach(SDL_LOG_CATEGORY_APPLICATION);
  SDL_SetLogPriorities(SDL_LOG_PRIORITY_WARN);
  drvLogEach(SDL_LOG_CATEGORY_CUSTOM + 5);
  printf("prefix %d", SDL_SetLogPriorityPrefix(SDL_LOG_PRIORITY_WARN, "careful: "));
  printf(" invalid %d\n", SDL_SetLogPriorityPrefix(SDL_LOG_PRIORITY_COUNT, "x"));
  SDL_ClearError();
  SDL_LogMessage(SDL_LOG_CATEGORY_RENDER, SDL_LOG_PRIORITY_WARN, "message %05.1f %c", 2.25, 'z');
  drvLogV(SDL_LOG_CATEGORY_GPU, "v %s %u", "list", 77u);
  SDL_LogMessage(SDL_LOG_CATEGORY_RENDER, SDL_LOG_PRIORITY_INVALID, "invalid priority");
  SDL_LogMessage(SDL_LOG_CATEGORY_RENDER, SDL_LOG_PRIORITY_COUNT, "priority past the last");
  SDL_SetLogPriorityPrefix(SDL_LOG_PRIORITY_WARN, NULL);
  longText = (char*)SDL_malloc(10000);
  SDL_memset(longText, 'k', 9999);
  longText[9999] = '\0';
  SDL_LogError(SDL_LOG_CATEGORY_ERROR, "%s|%s", longText, "end");
  SDL_free(longText);
  SDL_ResetLogPriorities();
  SDL_SetHint(SDL_HINT_LOGGING, "app=trace,audio=error,test=verbose,*=critical");
  printf("from the hint");
  for (category = 0; category <= SDL_LOG_CATEGORY_CUSTOM; category++)
    printf(" %d", SDL_GetLogPriority(category));
  printf("\n");
  SDL_SetHint(SDL_HINT_LOGGING, "warn");
  printf("one level %d %d\n", SDL_GetLogPriority(SDL_LOG_CATEGORY_APPLICATION), SDL_GetLogPriority(SDL_LOG_CATEGORY_VIDEO));
  SDL_ResetHint(SDL_HINT_LOGGING);
  SDL_ResetLogPriorities();
  SDL_InitSubSystem(SDL_INIT_EVENTS);
  SDL_SetHint(SDL_HINT_EVENT_LOGGING, "1");
  SDL_zero(event);
  event.type = SDL_EVENT_USER + 3;
  event.user.timestamp = 123456789;
  event.user.code = 99;
  SDL_PushEvent(&event);
  event.type = SDL_EVENT_QUIT;
  event.quit.timestamp = 5;
  SDL_PushEvent(&event);
  while (SDL_PollEvent(&event))
    polled++;
  SDL_ResetHint(SDL_HINT_EVENT_LOGGING);
  SDL_QuitSubSystem(SDL_INIT_EVENTS);
  SDL_SetLogOutputFunction(previous, previousData);
  printf("logged %d, polled %d\n", count, polled);
}

/* ---- dates and times (UTC: the machine's zone decides nothing) ---- */

static void testTime(void)
{
  static const SDL_Time times[] = {0, 1, -1, 951782400LL * SDL_NS_PER_SECOND, 1700000000123456789LL,
                                   -2208988800LL * SDL_NS_PER_SECOND, 4102444799LL * SDL_NS_PER_SECOND + 999999999,
                                   9000000000LL * SDL_NS_PER_SECOND};
  static const int dates[][3] = {{2000, 2, 29}, {1900, 2, 28}, {2024, 12, 31}, {1970, 1, 1}, {2100, 3, 1}, {1601, 1, 1},
                                 {2023, 2, 29}, {2023, 13, 1}};
  /* (date-times at each field's edges, a leap second's 60 among them: year, month, day, hour, minute, second,
     nanosecond, offset) */
  static const int fields[][8] = {{2016, 12, 31, 23, 59, 60, 0, 0}, {2016, 12, 31, 23, 59, 61, 0, 0},
                                  {2016, 12, 31, 23, 60, 0, 0, 0},  {2016, 12, 31, 24, 0, 0, 0, 0},
                                  {2016, 12, 32, 0, 0, 0, 0, 0},    {2016, 11, 31, 0, 0, 0, 0, 0},
                                  {2016, 2, 29, 0, 0, 0, 0, 0},     {2015, 2, 29, 0, 0, 0, 0, 0},
                                  {2016, 0, 1, 0, 0, 0, 0, 0},      {2016, 13, 1, 0, 0, 0, 0, 0},
                                  {2016, 1, 0, 0, 0, 0, 0, 0},      {2016, 1, 1, -1, 0, 0, 0, 0},
                                  {2016, 1, 1, 0, -1, 0, 0, 0},     {2016, 1, 1, 0, 0, -1, 0, 0},
                                  {2016, 1, 1, 0, 0, 0, -1, 0},     {2016, 1, 1, 0, 0, 0, 999999999, 0},
                                  {2016, 1, 1, 0, 0, 0, 1000000000, 0}, {2016, 1, 1, 0, 0, 0, 0, 3600},
                                  {2016, 1, 1, 0, 0, 0, 0, -45000}};
  SDL_DateTime dt;
  SDL_Time back = 0;
  Uint32 low = 0, high = 0;
  size_t i;
  drvSection("dates and times");
  for (i = 0; i < sizeof(times) / sizeof(times[0]); i++)
  {
    SDL_zero(dt);
    printf("%lld: %d", (long long)times[i], SDL_TimeToDateTime(times[i], &dt, false));
    printf(" %04d-%02d-%02d %02d:%02d:%02d.%09d dow %d offset %d", dt.year, dt.month, dt.day, dt.hour, dt.minute, dt.second,
           dt.nanosecond, dt.day_of_week, dt.utc_offset);
    printf(" back %d", SDL_DateTimeToTime(&dt, &back));
    printf(" %d", back == times[i]);
    SDL_TimeToWindows(times[i], &low, &high);
    printf(" windows %08x %08x %d\n", low, high, SDL_TimeFromWindows(low, high) == times[i] / 100 * 100);
  }
  for (i = 0; i < sizeof(dates) / sizeof(dates[0]); i++)
  {
    printf("%04d-%02d-%02d: days %d", dates[i][0], dates[i][1], dates[i][2], SDL_GetDaysInMonth(dates[i][0], dates[i][1]));
    printf(" day of year %d", SDL_GetDayOfYear(dates[i][0], dates[i][1], dates[i][2]));
    printf(" of week %d\n", SDL_GetDayOfWeek(dates[i][0], dates[i][1], dates[i][2]));
  }
  for (i = 0; i < sizeof(fields) / sizeof(fields[0]); i++)
  {
    bool ok;
    SDL_zero(dt);
    dt.year = fields[i][0];
    dt.month = fields[i][1];
    dt.day = fields[i][2];
    dt.hour = fields[i][3];
    dt.minute = fields[i][4];
    dt.second = fields[i][5];
    dt.nanosecond = fields[i][6];
    dt.utc_offset = fields[i][7];
    back = 0;
    SDL_ClearError();
    ok = SDL_DateTimeToTime(&dt, &back);
    printf("%04d-%02d-%02d %02d:%02d:%02d.%09d %+d: %d %lld [%s]\n", dt.year, dt.month, dt.day, dt.hour, dt.minute,
           dt.second, dt.nanosecond, dt.utc_offset, ok, (long long)back, drvError());
  }
  SDL_ClearError();
}

/* ---- files and directories, and a storage of them (the harness's own folder, which it makes and removes) ---- */

static SDL_EnumerationResult SDLCALL drvCollectEntry(void* userdata, const char* dirname, const char* fname)
{
  char** names = (char**)userdata;
  int i = 0;
  (void)dirname;
  while (names[i])
    i++;
  if (i < 31)
    names[i] = SDL_strdup(fname);
  return SDL_ENUM_CONTINUE;
}

static void drvPrintEntries(char** names, const char* what)
{
  int count = 0, i;
  while (names[count])
    count++;
  SDL_qsort(names, (size_t)count, sizeof(char*), drvCompareNames);
  printf("%s %d:", what, count);
  for (i = 0; i < count; i++)
  {
    printf(" %s", names[i]);
    SDL_free(names[i]);
    names[i] = NULL;
  }
  printf("\n");
}

static void drvPrintGlob(char** found, int count, const char* what)
{
  int i;
  printf("%s %d:", what, count);
  if (found)
    SDL_qsort(found, (size_t)count, sizeof(char*), drvCompareNames);
  for (i = 0; i < count; i++)
    printf(" %s", found[i]);
  printf("\n");
  SDL_free(found);
}

static void drvPrintInfo(const char* path)
{
  SDL_PathInfo info;
  SDL_zero(info);
  printf("info %s %d", path, SDL_GetPathInfo(path, &info));
  printf(" type %d", info.type);
  if (info.type == SDL_PATHTYPE_FILE)
    printf(" size %llu", (unsigned long long)info.size);
  printf("\n");
  SDL_ClearError();
}

static const char* const drvPaths[] = {"drv-files/b/c/deep.txt", "drv-files/b/c", "drv-files/b/two.bin", "drv-files/b",
                                       "drv-files/one.txt", "drv-files/made/moved.dat", "drv-files/made/copy.dat",
                                       "drv-files/made", "drv-files/stored.dat", "drv-files/two.bin", "drv-files"};

static void testFiles(void)
{
  static const char text[] = "kpp harness file\nsecond line\n";
  char* names[32] = {0};
  char buffer[64];
  void* loaded;
  size_t size = 0, i;
  SDL_IOStream* io;
  SDL_Storage* storage;
  SDL_PathInfo info;
  Uint64 length = 0;
  int count = 0;
  drvSection("files, directories and file storage");
  for (i = 0; i < sizeof(drvPaths) / sizeof(drvPaths[0]); i++)
    SDL_RemovePath(drvPaths[i]); /* (what a run that stopped left) */
  printf("create %d", SDL_CreateDirectory("drv-files/b/c"));
  printf(" again %d\n", SDL_CreateDirectory("drv-files/b/c"));
  printf("save %d", SDL_SaveFile("drv-files/one.txt", text, sizeof(text) - 1));
  loaded = SDL_LoadFile("drv-files/one.txt", &size);
  printf(" load %d %d %d\n", loaded != NULL, (int)size, loaded && memcmp(loaded, text, size) == 0);
  SDL_free(loaded);
  io = SDL_IOFromFile("drv-files/two.bin", "w+b");
  printf("io %d", io != NULL);
  printf(" write %d", (int)SDL_WriteIO(io, text, 10));
  printf(" u32 %d", SDL_WriteU32BE(io, 0xDEADBEEFu));
  printf(" printf %d", (int)SDL_IOprintf(io, "[%d %s]", 42, "x"));
  printf(" seek %lld", (long long)SDL_SeekIO(io, 2, SDL_IO_SEEK_SET));
  printf(" read %d", (int)SDL_ReadIO(io, buffer, 12));
  printf(" [%.8s]", buffer);
  printf(" size %lld", (long long)SDL_GetIOSize(io));
  printf(" close %d\n", SDL_CloseIO(io));
  printf("copy %d", SDL_CopyFile("drv-files/one.txt", "drv-files/b/c/deep.txt"));
  printf(" rename %d", SDL_RenamePath("drv-files/two.bin", "drv-files/b/two.bin"));
  printf(" missing %d", SDL_CopyFile("drv-files/none.txt", "drv-files/x.txt"));
  printf(" missing load %d\n", SDL_LoadFile("drv-files/none.txt", &size) != NULL);
  SDL_ClearError();
  drvPrintInfo("drv-files");
  drvPrintInfo("drv-files/one.txt");
  drvPrintInfo("drv-files/b/two.bin");
  drvPrintInfo("drv-files/none");
  printf("enumerate %d ", SDL_EnumerateDirectory("drv-files", drvCollectEntry, names));
  drvPrintEntries(names, "entries");
  drvPrintGlob(SDL_GlobDirectory("drv-files", "*.txt", 0, &count), count, "glob *.txt");
  drvPrintGlob(SDL_GlobDirectory("drv-files", "B/*", SDL_GLOB_CASEINSENSITIVE, &count), count, "glob B/* nocase");
  drvPrintGlob(SDL_GlobDirectory("drv-files", NULL, 0, &count), count, "glob all");
  storage = SDL_OpenFileStorage("drv-files");
  printf("storage %d ready %d", storage != NULL, SDL_StorageReady(storage));
  printf(" size %d", SDL_GetStorageFileSize(storage, "one.txt", &length));
  printf(" %llu", (unsigned long long)length);
  SDL_zeroa(buffer);
  printf(" read %d", SDL_ReadStorageFile(storage, "one.txt", buffer, length));
  printf(" [%.16s]", buffer);
  printf(" short %d", SDL_ReadStorageFile(storage, "one.txt", buffer, 5));
  printf(" [%s]", drvError());
  SDL_ClearError();
  printf(" write %d", SDL_WriteStorageFile(storage, "stored.dat", text, 7));
  printf(" directory %d", SDL_CreateStorageDirectory(storage, "made"));
  printf(" copy %d", SDL_CopyStorageFile(storage, "stored.dat", "made/copy.dat"));
  printf(" rename %d\n", SDL_RenameStoragePath(storage, "made/copy.dat", "made/moved.dat"));
  SDL_zero(info);
  printf("storage info %d", SDL_GetStoragePathInfo(storage, "made/moved.dat", &info));
  printf(" type %d size %llu", info.type, (unsigned long long)info.size);
  printf(" enumerate %d ", SDL_EnumerateStorageDirectory(storage, "made", drvCollectEntry, names));
  drvPrintEntries(names, "entries");
  drvPrintGlob(SDL_GlobStorageDirectory(storage, NULL, "*.dat", 0, &count), count, "storage glob");
  printf("outside %d", SDL_ReadStorageFile(storage, "../drv-outside", buffer, 1));
  printf(" [%s]\n", drvError());
  SDL_ClearError();
  printf("remove %d", SDL_RemoveStoragePath(storage, "made/moved.dat"));
  printf(" %d", SDL_RemoveStoragePath(storage, "made"));
  printf(" %d", SDL_RemoveStoragePath(storage, "stored.dat"));
  printf(" close %d\n", SDL_CloseStorage(storage));
  printf("remove %d", SDL_RemovePath("drv-files/b/c/deep.txt"));
  printf(" %d", SDL_RemovePath("drv-files/b/c"));
  printf(" not empty %d", SDL_RemovePath("drv-files/b"));
  printf(" %d", SDL_RemovePath("drv-files/b/two.bin"));
  printf(" %d", SDL_RemovePath("drv-files/b"));
  printf(" %d", SDL_RemovePath("drv-files/one.txt"));
  printf(" %d", SDL_RemovePath("drv-files"));
  printf(" gone %d\n", SDL_RemovePath("drv-files"));
  SDL_ClearError();
}

/* (DRV_ONLY=testName runs that test alone, after the start: for a debugger or valgrind) */
static int drvRun(const char* name)
{
  const char* only = getenv("DRV_ONLY");
  return only == NULL || strcmp(only, name) == 0;
}

int main(int argc, char** argv)
{
  (void)argc;
  (void)argv;
  setvbuf(stdout, NULL, getenv("DRV_LINES") ? _IONBF : _IOFBF, 1 << 16);
  /* (headless: the dummy drivers, set before SDL starts them) */
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
  /* (no gamepad of the machine's, of any of SDL's ways to find one: the virtual joysticks alone) */
  SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI, "0");
  SDL_SetHint(SDL_HINT_JOYSTICK_RAWINPUT, "0");
  SDL_SetHint(SDL_HINT_JOYSTICK_WGI, "0");
  SDL_SetHint(SDL_HINT_JOYSTICK_DIRECTINPUT, "0");
  SDL_SetHint(SDL_HINT_JOYSTICK_GAMEINPUT, "0");
  SDL_SetHint(SDL_HINT_XINPUT_ENABLED, "0");
  printf("SDL %d revision %s platform %s\n", SDL_GetVersion(), SDL_GetRevision(), SDL_GetPlatform());
  printf("error before init [%s]\n", drvError());
  SDL_SetError("formatted %d %s %.2f", 12, "error", 0.5);
  printf("error [%s]", drvError());
  SDL_ClearError();
  printf(" cleared [%s]\n", drvError());
  if (drvRun("testFormat"))
    testFormat();
  if (drvRun("testScan"))
    testScan();
  if (drvRun("testNumbers"))
    testNumbers();
  if (drvRun("testStrings"))
    testStrings();
  if (drvRun("testStdlib"))
    testStdlib();
  if (drvRun("testMath"))
    testMath();
  if (drvRun("testEnvironment"))
    testEnvironment();
  if (drvRun("testHints"))
    testHints();
  if (drvRun("testProperties"))
    testProperties();
  if (drvRun("testStreams"))
    testStreams();
  if (drvRun("testRects"))
    testRects();
  if (drvRun("testPixelFormats"))
    testPixelFormats();
  if (drvRun("testConversions"))
    testConversions();
  if (drvRun("testYUV"))
    testYUV();
  if (drvRun("testBlits"))
    testBlits();
  if (drvRun("testScaling"))
    testScaling();
  if (drvRun("testFills"))
    testFills();
  if (drvRun("testImageFiles"))
    testImageFiles();
  if (drvRun("testAudioConversion"))
    testAudioConversion();
  if (drvRun("testAudioStreams"))
    testAudioStreams();
  if (drvRun("testMixAudio"))
    testMixAudio();
  if (drvRun("testWaves"))
    testWaves();
  if (drvRun("testAudioDevices"))
    testAudioDevices();
  if (drvRun("testEventDescriptions"))
    testEventDescriptions();
  if (drvRun("testEventQueue"))
    testEventQueue();
  if (drvRun("testKeyboardNames"))
    testKeyboardNames();
  if (drvRun("testGamepadNames"))
    testGamepadNames();
  if (drvRun("testJoysticks"))
    testJoysticks();
  if (drvRun("testDisplays"))
    testDisplays();
  if (drvRun("testWindows"))
    testWindows();
  if (drvRun("testInput"))
    testInput();
  if (drvRun("testClipboard"))
    testClipboard();
  if (drvRun("testRenderer"))
    testRenderer();
  if (drvRun("testWindowRenderer"))
    testWindowRenderer();
  if (drvRun("testThreads"))
    testThreads();
  if (drvRun("testLog"))
    testLog();
  if (drvRun("testTime"))
    testTime();
  if (drvRun("testFiles"))
    testFiles();
  SDL_Quit();
  fflush(stdout);
  return 0;
}
