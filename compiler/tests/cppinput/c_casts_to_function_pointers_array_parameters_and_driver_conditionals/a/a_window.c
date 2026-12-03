#include <stdlib.h>
#include "a_window.h"

int create_a(Window *window)
{
  DriverData *data = calloc(1, sizeof(*data));
  if (!data)
    return 0;
  data->width = window->id * 10;
  window->internal = data;
  return 1;
}

int parent_width_a(Window *window)
{
  DriverData *parent_data = window->parent ? window->parent->internal : NULL;
  return parent_data ? parent_data->width : -1;
}

void destroy_a(Window *window)
{
  free(window->internal);
  window->internal = NULL;
}
