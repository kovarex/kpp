/* A C library whose config names its files (its sources.txt: SDL3's, the files each platform's build compiles), each a
   root of its conversion, in directories of one name: src/audio/dummy/ and src/video/dummy/, each with a null.c, and
   src/gpu/ and src/render/gpu/. The files were keyed below their directory's name, `dummy/null.kpp` and `gpu/...`: the
   two null.c were one file, written into one of the dummy directories, and the files of both gpu directories went into
   one of them. A root's name is as many of its directories' names as tell it from the other roots' (audio/dummy and
   video/dummy, src/gpu and render/gpu), so that each file is written at its path below the base. */
#include "audio/dummy/null.h"
#include "video/dummy/null.h"
#include "gpu/gpu.h"
#include "render/gpu/render.h"

int main(void)
{
  return audioNull() + videoNull() + gpuCount() + renderCount() == 10 ? 0 : 1;
}
