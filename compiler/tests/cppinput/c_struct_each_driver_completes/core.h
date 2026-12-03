#ifndef CORE_H
#define CORE_H

typedef struct DriverData DriverData;

typedef struct Window
{
  int id;
  DriverData *internal;
} Window;

DriverData *window_data(Window *window);

int create_a(Window *window);
int value_a(Window *window);
void destroy_a(Window *window);

int create_b(Window *window);
int value_b(Window *window);
void destroy_b(Window *window);

#endif
