/* The library's own printf and fprintf, as curl's curl_printf.h makes them (`#define fprintf curl_mfprintf`) and
   SDL3's hidapi Steam driver its printf (`#define printf SDL_Log`): where the macro holds, a call of either is a call
   of the library's function, which reads the format itself, so the conversion keeps the call as C has it. The printf
   rewrite took the name for C's and wrote the format as print pieces, which the macro's function then took for its
   arguments: curl's cookie jar line `fprintf(out, "%s\n", format_ptr)` became `curl_mfprintf(out, format_ptr, "\n")`,
   the line printed as a format (no line end, and a cookie's % read as a conversion). */
#include <stdio.h>

extern char library_text[200];
extern int library_calls;
int library_printf(const char *format, ...);
int library_fprintf(FILE *out, const char *format, ...);

#undef printf
#undef fprintf
#define printf library_printf
#define fprintf library_fprintf
