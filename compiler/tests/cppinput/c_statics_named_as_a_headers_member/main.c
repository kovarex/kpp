#include "info.h"

int main(void)
{
  if (count_names(version_info()) != 2 || handler_count() != 3 || version_info()->names[1][0] != 'f')
    return 1;
  return 0;
}
