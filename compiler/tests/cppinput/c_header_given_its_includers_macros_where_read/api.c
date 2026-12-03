#include "api.h"

int api_is_error(int code)
{
  return code != 0;
}

int api_version(void)
{
  return 3;
}
