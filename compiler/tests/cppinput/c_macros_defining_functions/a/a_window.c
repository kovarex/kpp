#include <stdlib.h>
#include "a_window.h"

int create_a(Window *window)
{
  window->internal = (DriverData *)calloc(1, sizeof(DriverData));
  if (!window->internal)
    return 0;
  window->internal->count = 7;
  return 1;
}

void destroy_a(Window *window)
{
  free(window->internal);
  window->internal = NULL;
}

WINDOW_COUNT_impl(a)
