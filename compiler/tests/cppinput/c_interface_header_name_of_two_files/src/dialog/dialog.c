/* c-headers.txt names an interface header by a name that two files of the conversion have (SDL3's SDL_dialog.h, its
   interface's include/SDL3/SDL_dialog.h and the dialog drivers' src/dialog/SDL_dialog.h): an error that says so,
   where the converter took both for the interface and kept the drivers' header as C. */
#include <thing/dialog.h>
#include "dialog.h"

int thing_dialog_count(void)
{
  return thing_sys_dialogs() + 1;
}

int main(void)
{
  return thing_dialog_count() == 2 ? 0 : 1;
}
