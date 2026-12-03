#include "info.h"

static const int names[] = {1, 2, 3};

int handler_count(void)
{
  return (int)(sizeof(names) / sizeof(names[0]));
}

int count_names(const struct info *names)
{
  return names->count;
}
