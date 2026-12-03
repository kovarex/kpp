#include "level.h"
#include "user.h"
#include "callbacks.h"

int helper_level(void)
{
  return LEVEL;
}

int helper_callback(void)
{
  return default_callback();
}

int user_value(void)
{
  return LEVEL;
}
