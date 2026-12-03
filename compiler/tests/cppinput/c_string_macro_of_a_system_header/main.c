/* A string macro of the library made of a system header's (SDL_stdinc.h's `#define SDL_PRIu32 PRIu32` where
   inttypes.h has PRIu32, its own "u" where not), beside literals, as SDL_mixer's decoder_wav.c formats its errors
   (`"Couldn't read %" SDL_PRIu32 " bytes"`): its name is not in capitals, which the parse took for a macro's beside a
   literal, and its text came from no file the converter reads, so the parse failed. It is the system header's
   literal now (system-macros-PLATFORM.txt), on each platform, and so is PRIu32 itself beside a literal. */
#include <stdio.h>
#include <string.h>
#include <inttypes.h>

#ifdef PRIu32
#define LIB_PRIu32 PRIu32
#else
#define LIB_PRIu32 "u"
#endif

int main(void)
{
  char text[64];
  uint32_t count = 4000000000u;
  snprintf(text, sizeof(text), "read %" LIB_PRIu32 " of %" PRIu32 " bytes", count, (uint32_t)7);
  return strcmp(text, "read 4000000000 of 7 bytes") == 0 ? 0 : 1;
}
