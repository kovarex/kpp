#include <stdlib.h>
#include "b_window.h"

int create_b(Window *window)
{
  DriverData *data = calloc(1, sizeof(*data));
  if (!data)
    return 0;
  data->height = window->id * 100;
  window->internal = data;
  return 1;
}

int parent_height_b(Window *window)
{
  DriverData *parent_data = !window->parent ? NULL : (window->parent->internal);
  return parent_data ? parent_data->height : -1;
}

void destroy_b(Window *window)
{
  free(window->internal);
  window->internal = NULL;
}
