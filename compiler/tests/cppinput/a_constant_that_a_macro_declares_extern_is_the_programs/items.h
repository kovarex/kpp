#pragma once

struct Item
{
  int value;
  const char *name;
};

namespace lib
{

#define DEF_ITEMS(id) extern const Item id[];
#define DEF_NAMED(id) DEF_ITEMS(id##_items)
#define COLOR_LIST(X) X(red) X(green)
#define DEF_COLOR(id) extern const int id##_color;
DEF_ITEMS(axis_items)
DEF_NAMED(plane)
COLOR_LIST(DEF_COLOR)

#define API_DATA extern
API_DATA const int limit;

int stepped();

}
