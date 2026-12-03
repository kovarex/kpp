/* Integers narrowed in braces: SDL_mixer's `const char key[4] = { buffer[0], buffer[1], buffer[2], 0 };` of a Uint8
   buffer and its Ogg Vorbis decoder's `const SDL_AudioSpec spec = { format, vi->channels, vi->rate };`, a long rate
   for an int freq. C converts each value as an assignment would; kpp's brace initialization, as C++'s, refuses a
   narrowing conversion of a value that is not a constant, so the conversion writes the conversion C makes,
   `(char)buffer[0]`. C's long is 64 bits on Linux and 32 on Windows: its value is cast to an int on both, so that
   the platforms' texts are one (on Windows the cast converts nothing). A constant that fits is left as it is. */
typedef unsigned char Uint8;

typedef struct
{
  int format;
  int channels;
  int freq;
} audio_spec;

typedef struct
{
  int channels;
  long rate;
} vorbis_info;

int main(void)
{
  Uint8 buffer[4] = { 200, 65, 66, 67 };
  vorbis_info info = { 2, 44100 };
  vorbis_info* vi = &info;
  unsigned short wide = 65535;
  const char key[4] = { buffer[0], buffer[1], buffer[2], 0 };
  const audio_spec spec = { 1, vi->channels, vi->rate };
  short narrow[2] = { wide, 7 };
  if (key[0] != (char)200 || key[1] != 'A' || key[3] != 0)
    return 1;
  if (spec.freq != 44100 || spec.channels != 2)
    return 2;
  if (narrow[0] != -1 || narrow[1] != 7)
    return 3;
  return 0;
}
