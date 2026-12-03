#ifndef CORE_H
#define CORE_H

typedef struct DriverData DriverData;

typedef struct Window
{
  int id;
  DriverData *internal;
  struct Window *parent;
} Window;

int create_a(Window *window);
int parent_width_a(Window *window);
void destroy_a(Window *window);

int create_b(Window *window);
int parent_height_b(Window *window);
void destroy_b(Window *window);

#endif
