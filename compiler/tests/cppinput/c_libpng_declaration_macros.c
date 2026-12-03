/* libpng's declarations through macros (pngconf.h, pngpriv.h): PNG_FUNCTION's `attributes type name args`,
   PNG_INTERNAL_FUNCTION's `extern` before it, PNG_EXPORTA's name in parentheses after a calling convention,
   PNG_CALLBACK's function pointer type, and attribute macros with a definition for each compiler (PNG_NORETURN,
   PNG_ALLOCATED, PNG_DEPRECATED). The parse read each use as a macro's call, which declares nothing ("the declaration
   declares nothing"); the conversion now writes out the expansion, a declaration, the attributes left out but noreturn,
   kpp's [[noreturn]] before it (png_fail's; dropped too until 2026-12-03, png_default_error's in libpng). libpng's C
   definitions of its casts too: png_voidcast's argument in parentheses and png_aligncast's after (void*), each given
   the cast kpp asks for (the argument without the blanks around it). And a function defined with a calling convention's
   macro inside the parentheses around its name, pngrutil.c's
   `png_uint_32 (PNGAPI png_get_uint_32)(png_const_bytep buf)`, which the parse read as a variable's initialization. */
#include <stdlib.h>
#include <string.h>

#define PNGCAPI
#define PNGCBAPI PNGCAPI
#define PNGAPI PNGCAPI
#define PNG_IMPEXP
#define PNG_LINKAGE_API extern
#define PNG_LINKAGE_FUNCTION extern
#define PNG_FUNCTION(type, name, args, attributes) attributes type name args
#define PNG_EXPORT_TYPE(type) PNG_IMPEXP type
#define PNG_EXPORTA(ordinal, type, name, args, attributes) \
      PNG_FUNCTION(PNG_EXPORT_TYPE(type), (PNGAPI name), args, \
      PNG_LINKAGE_API attributes)
#define PNG_EMPTY /*empty list*/
#define PNG_EXPORT(ordinal, type, name, args) \
   PNG_EXPORTA(ordinal, type, name, args, PNG_EMPTY)
#define PNG_CALLBACK(type, name, args) type (PNGCBAPI name) args
#define PNG_INTERNAL_FUNCTION(type, name, args, attributes)\
      PNG_LINKAGE_FUNCTION PNG_FUNCTION(type, name, args, PNG_EMPTY attributes)
#if defined(__GNUC__)
#  define PNG_NORETURN __attribute__((__noreturn__))
#  define PNG_ALLOCATED __attribute__((__malloc__))
#  define PNG_DEPRECATED __attribute__((__deprecated__))
#elif defined(_MSC_VER)
#  define PNG_NORETURN __declspec(noreturn)
#  define PNG_ALLOCATED __declspec(restrict)
#  define PNG_DEPRECATED __declspec(deprecated)
#else
#  define PNG_NORETURN
#  define PNG_ALLOCATED
#  define PNG_DEPRECATED
#endif
#define png_voidcast(type, value) (value)
#define png_aligncast(type, value) ((void*)(value))

typedef struct
{
  int failures;
  char message[64];
} png_struct;
typedef PNG_CALLBACK(void, *png_error_ptr, (png_struct*, const char*));

PNG_EXPORT(1, int, png_sum, (const int* values, int count));
PNG_EXPORTA(2, int, png_old_sum, (const int* values, int count), PNG_DEPRECATED);
PNG_EXPORTA(3, void*, png_allocate, (size_t size), PNG_ALLOCATED);
PNG_INTERNAL_FUNCTION(void, png_record, (png_struct* png, const char* message), PNG_EMPTY);
PNG_INTERNAL_FUNCTION(int, png_twice, (int value), PNG_EMPTY);
PNG_EXPORT(4, unsigned, png_get_uint_32, (const unsigned char* buf));

int PNGAPI
png_sum(const int* values, int count)
{
  int sum = 0;
  for (int i = 0; i < count; ++i)
    sum += values[i];
  return sum;
}

int PNGAPI
png_old_sum(const int* values, int count)
{
  return png_sum(values, count);
}

PNG_FUNCTION(void*, PNGAPI
png_allocate, (size_t size), PNG_ALLOCATED)
{
  return malloc(size);
}

void /* PRIVATE */
png_record(png_struct* png, const char* message)
{
  png->failures++;
  strncpy(png->message, message, sizeof png->message - 1);
}

int (png_twice)(int value)
{
  return value * 2;
}

unsigned (PNGAPI
png_get_uint_32)(const unsigned char* buf)
{
  return ((unsigned)buf[0] << 24) | ((unsigned)buf[1] << 16) | ((unsigned)buf[2] << 8) | (unsigned)buf[3];
}

PNG_FUNCTION(void, png_fail, (int code), PNG_NORETURN)
{
  exit(code);
}

int main(void)
{
  int values[3] = {1, 2, 3};
  const unsigned char bytes[4] = {0xDE, 0xAD, 0xBE, 0xEF};
  png_struct* png = png_voidcast(png_struct*, png_allocate(sizeof(png_struct)));
  memset(png, 0, sizeof *png);
  png_error_ptr record = png_record;
  record(png, "recorded");
  int* aligned = png_voidcast(int*, png_aligncast(int*, &values[0]) );
  if (png_sum(values, 3) != 6 || png_old_sum(aligned, 2) != 3 || png->failures != 1 || strcmp(png->message, "recorded") != 0 ||
      png_twice(4) != 8 || png_get_uint_32(bytes) != 0xDEADBEEFu)
    png_fail(1);
  free(png);
  return 0;
}
