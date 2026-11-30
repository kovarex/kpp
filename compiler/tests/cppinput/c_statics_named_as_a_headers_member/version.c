#include "info.h"

static const char *const names[] = {"dict", "file", 0};
static const struct info version = {names, 2};

const struct info *version_info(void)
{
  return &version;
}
