#include <thing/dialog.h>
#include "dialog.h"

int thing_dialog_count(void)
{
  return thing_sys_dialogs() + 1;
}
