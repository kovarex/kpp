#include <stdlib.h>
#include "a_window.h"

static int area(const DriverData *data)
{
  return data->width * data->height;
}

int create_a(Window *window)
{
  DriverData *data = (DriverData *)calloc(1, sizeof(*window->internal));
  if (!data)
    return 0;
  window->internal = data;
  window->internal->width = 3;
  data->height = window->id * 4;
  window->internal->size = A_LARGE;
  return window->internal == data;
}

int value_a(Window *window)
{
  DriverData *data = window_data(window);
  return data->width * window->internal->height == area(window->internal) && data->size == A_LARGE ? area(data) : -1;
}

void destroy_a(Window *window)
{
  free(window->internal);
  window->internal = NULL;
}
