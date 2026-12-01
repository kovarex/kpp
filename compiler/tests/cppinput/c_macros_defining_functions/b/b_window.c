#include <stdlib.h>
#include "b_window.h"

int create_b(Window *window)
{
  window->internal = (DriverData *)calloc(1, sizeof(DriverData));
  if (!window->internal)
    return 0;
  window->internal->scale = 0.5;
  window->internal->count = 10;
  return 1;
}

void destroy_b(Window *window)
{
  free(window->internal);
  window->internal = NULL;
}

WINDOW_COUNT_impl(b); /* (a `;` after it, which C allows as an extension) */
