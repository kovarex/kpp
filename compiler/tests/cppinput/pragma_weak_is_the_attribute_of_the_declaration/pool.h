#pragma once

extern "C"
{
int pool_size(void);
extern int pool_count;
}

typedef void (*Handler)();

struct Link
{
  const char *name;
  Handler handler;
};
