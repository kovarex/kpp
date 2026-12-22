// cppinput: an include of a C library's interface header (c-headers.txt) is that header, imported, in the folder of a
// converted file whose name has the same letters in other capitals too: a C++ build tells the two apart where file names
// have case, as audaspace's does its SndFile.h and libsndfile's `#include <sndfile.h>`. The converter compares paths
// without regard to case, took the include for the folder's own file and imported nothing: "'sound_format' is not
// declared".
#include "SoundFile.h"

#include <soundfile.h>

int SoundFile::rate() const
{
  sound_format format;
  format.rate = SOUND_RATE;
  format.channels = 2;
  return format.rate * format.channels;
}

int main()
{
  SoundFile file;
  return file.rate() == 88200 ? 0 : 1;
}
