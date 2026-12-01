/* A call through a pointer to a function, a struct member's, a variable's or a parameter's: hidapi's backends in SDL3,
   whose device keeps the backend's `void *device` beside a table of the backend's functions, which take its
   `hid_device *`, called as `device->backend->hid_close(device->device)`. C converts each argument to the pointer's
   parameter as it converts a function's: the void* to the object pointer, an int to the enumeration, an integer
   division to a double. The conversion converted a direct call's arguments only ("a pointer (void*) does not convert
   to thing_* without a cast"). */

typedef struct thing_ thing;
struct thing_
{
  int value;
};

enum mode
{
  MODE_OFF,
  MODE_ON
};

struct backend
{
  int (*read)(thing *t, enum mode m);
  void (*scale)(thing *t, double factor);
};

struct handle
{
  void *device;
  const struct backend *backend;
};

static int thing_read(thing *t, enum mode m)
{
  return m == MODE_ON ? t->value : 0;
}

static void thing_scale(thing *t, double factor)
{
  t->value = (int)(t->value * factor);
}

static const struct backend THING_BACKEND = { thing_read, thing_scale };

typedef int (*reader)(thing *t, enum mode m);

static int call_through(reader r, void *device, int on)
{
  return r(device, on);
}

int main(void)
{
  thing t = { 6 };
  struct handle h = { &t, &THING_BACKEND };
  int on = 1;
  reader r = thing_read;
  int (*direct)(thing *, enum mode) = thing_read;
  reader table[1] = { thing_read };
  int total = h.backend->read(h.device, on);
  total += (*h.backend->read)(h.device, on);
  total += r(h.device, on);
  total += direct(h.device, on);
  total += table[0](h.device, on);
  total += call_through(thing_read, h.device, on);
  h.backend->scale(h.device, 7 / 2);
  return total == 36 && t.value == 18 ? 0 : 1;
}
