/* SDL_kmsdrmvideo.c, which includes SDL_egl.h first, and device.h before video.h: at video.h's #include of plat.h C
   skips its sections, as sections it read before, when DEVICE_TYPES was not defined yet (native_handle an int). The
   converter preprocessed plat.h once, without DEVICE_TYPES, and at video.h's #include of it here preprocessed it again
   as C does, the sections C skips taken as it took them, but the #if in one of them as DEVICE_TYPES is here: its
   long, which C does not read here, was an error ("line 9 is read here, and dropped where the converter
   preprocessed it"). */
#include "plat.h"
#include "device.h"
#include "video.h"

native_handle plat_default(void)
{
  return 2;
}

int device_open(void)
{
  return 3;
}

native_handle video_handle(void)
{
  return (native_handle)device_open();
}

int main(void)
{
  return video_handle() == 3 && plat_default() == 2 && sizeof(native_handle) == sizeof(int) ? 0 : 1;
}
