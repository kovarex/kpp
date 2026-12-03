#ifndef CORE_H
#define CORE_H

typedef struct DriverData DriverData;

typedef struct Window
{
  int id;
  DriverData *internal;
} Window;

int create_a(Window *window);
int count_a(Window *window);
void destroy_a(Window *window);

int create_b(Window *window);
int count_b(Window *window);
void destroy_b(Window *window);

/* each driver's count, a function its driver's files define through the core's macro, which reads the driver's struct
   through the core's pointer */
#define WINDOW_COUNT_impl(DRIVER)                \
  int count_##DRIVER(Window *window)             \
  {                                              \
    return window->internal->count + window->id; \
  }

#endif
