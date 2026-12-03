#ifndef INTERNAL_H
#define INTERNAL_H
#include "api.h"

#define api_is_error fast_is_error

static int fast_is_error(int code)
{
  return code < 0;
}
#endif
