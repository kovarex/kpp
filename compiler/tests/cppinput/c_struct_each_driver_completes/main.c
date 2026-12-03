/* A struct the library declares in its core and each of its drivers completes in its own files: SDL3's SDL_WindowData,
   which SDL_sysvideo.h declares (`typedef struct SDL_WindowData SDL_WindowData;`, SDL_Window's `SDL_WindowData
   *internal`) and its X11, KMS/DRM and offscreen drivers define each with members of their own;
   SDL_VideoData, SDL_DisplayData, joystick_hwdata and SDL_PrivateAudioData too. In C, each driver's files see their
   driver's struct and the core's files none, through the pointer of the core's declarations, which is one type. kpp's
   names are the program's: each driver's struct has a name of its own, its directory's before the struct's
   (a_DriverData), in the files that read its definition and the headers that only such files include (b_util.h), and
   the core's declarations keep the struct's name, declared and not defined. Where a driver's code reads a pointer of
   the core's declarations (`window->internal`, window_data's result) it is cast to the driver's struct, and where it
   gives one its own (`window->internal = data`), to the core's: the two are one type in C. An assignment's value is
   its left side's (`made = window->internal = ...`, as SDL_pulseaudio.c's `h = device->hidden = ...`: the core's,
   cast to the driver's for made). An enumerator of the driver's struct is qualified by the driver's name for it. kpp
   found the struct declared twice and the second driver's members not in the first's. */
#include <stddef.h>
#include "core.h"

int main(void)
{
  Window a = {1, NULL};
  Window b = {2, NULL};
  if (!create_a(&a) || !create_b(&b))
    return 1;
  int good = value_a(&a) == 12 && value_b(&b) == 5 && window_data(&a) != window_data(&b);
  destroy_a(&a);
  destroy_b(&b);
  return good && !a.internal && !b.internal ? 0 : 1;
}
