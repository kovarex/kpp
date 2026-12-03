#include <stdlib.h>
#include <string.h>
#include "b_window.h"
#include "b_util.h"

int create_b(Window *window)
{
  DriverData *made;
  made = window->internal = (DriverData *)calloc(1, sizeof(DriverData));
  if (!made)
    return 0;
  DriverData *data = window->internal;
  data->scale = 0.5;
  strcpy(window->internal->name, "b");
  data->count = window->id * 5;
  return 1;
}

int b_twice(const DriverData *data)
{
  return data->count * 2;
}

int value_b(Window *window)
{
  double count = (double)window->internal->count;
  return (int)(count * window->internal->scale * 2) == b_twice(window->internal) / 2 ? window->internal->count / 2 : -1;
}

void destroy_b(Window *window)
{
  free(window->internal);
  window->internal = NULL;
}
