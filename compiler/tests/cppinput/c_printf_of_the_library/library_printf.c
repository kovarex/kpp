#include <stdarg.h>
#include <string.h>
#include "library_printf.h"

char library_text[200];
int library_calls = 0;

int library_printf(const char *format, ...)
{
  va_list args;
  size_t used = strlen(library_text);
  int written;
  va_start(args, format);
  written = vsnprintf(library_text + used, sizeof(library_text) - used, format, args);
  va_end(args);
  library_calls++;
  return written;
}

int library_fprintf(FILE *out, const char *format, ...)
{
  va_list args;
  int written;
  va_start(args, format);
  written = vfprintf(out, format, args);
  va_end(args);
  library_calls++;
  return written;
}
