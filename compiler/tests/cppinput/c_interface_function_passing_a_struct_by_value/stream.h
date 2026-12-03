/* A scoped library's interface (interface.txt), as vorbisfile.h is vorbis's: C code that includes it calls its
   functions by their C names, sdl-mixer's decoder_vorbis.c calls ov_open_callbacks, which takes its callbacks by
   value. */
#ifndef STREAM_H
#define STREAM_H

typedef struct
{
  int (*read)(void *source, int size);
  int (*close)(void *source);
  int extra;
  int scale;
} stream_callbacks;

int stream_open(void *source, stream_callbacks callbacks);

#endif
