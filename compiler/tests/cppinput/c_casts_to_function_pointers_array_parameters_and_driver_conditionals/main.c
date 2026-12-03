/* Three of C's conversions that the conversion did not write as the casts kpp asks for, found converting SDL3 for
   Linux. A void* given to a pointer to a function declared without a typedef, whose type has no spelling a cast
   writes: SDL3's tray keeps `dlsym(libappindicator, "app_indicator_new")` in its `static AppIndicator
   *(*app_indicator_new)(...)`, cast to `decltype` of what is assigned, or of the declaration's name. A parameter
   declared as an array, which C adjusts to a pointer: hidapi's Steam driver gives its `const void *data` to
   `SetFeatureReport(SDL_HIDAPI_Device *dev, const unsigned char uBuffer[65], ...)`. And a conditional that chooses a
   pointer of the core's declarations to a struct each driver completes (c_struct_each_driver_completes) for the
   driver's own: X11's `SDL_WindowData *parent_data = parent ? parent->internal : NULL;`. kpp refused each ("a pointer
   (void*) does not convert to int32(int32)* without a cast", "a pointer (const void*) does not convert to const
   uint8* without a cast", "a pointer (DriverData*) does not convert to a_DriverData* without a cast"). */
#include <stddef.h>
#include "core.h"

static int report(const unsigned char buffer[4], int size)
{
  return buffer[0] + size;
}

static int send_effect(const void *data, int size)
{
  return report(data, size);
}

static int twice(int x)
{
  return x * 2;
}

static void *symbols[1];
static int (*doubled)(int);

static void *find(int which)
{
  return symbols[which];
}

int main(void)
{
  Window a_parent = {1, NULL, NULL};
  Window a_child = {2, NULL, &a_parent};
  Window b_parent = {3, NULL, NULL};
  Window b_child = {4, NULL, &b_parent};
  unsigned char bytes[4] = {5, 0, 0, 0};
  symbols[0] = (void *)twice;
  doubled = find(0);
  int (*local)(int) = find(0);
  if (!create_a(&a_parent) || !create_a(&a_child) || !create_b(&b_parent) || !create_b(&b_child))
    return 1;
  int good = parent_width_a(&a_child) == 10 && parent_width_a(&a_parent) == -1 && parent_height_b(&b_child) == 300 &&
             parent_height_b(&b_parent) == -1 && doubled(3) == 6 && local(4) == 8 && send_effect(bytes, 4) == 9;
  destroy_a(&a_parent);
  destroy_a(&a_child);
  destroy_b(&b_parent);
  destroy_b(&b_child);
  return good ? 0 : 1;
}
