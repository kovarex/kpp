#ifndef SOUNDFILE_H
#define SOUNDFILE_H

enum
{
  SOUND_RATE = 44100
};

typedef struct sound_format
{
  int rate;
  int channels;
} sound_format;

#endif
