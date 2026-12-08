#include "feature.h"
#include "local.h"

int lacking()
{
  Settings settings;
  Box<int> box;
#ifdef WITH_FEATURE
  return 1 + settings.size + box.value + Widget().height() - Widget().width() - 2;
#else
  return 2 + settings.size + box.value + Widget().height() - Widget().width() - 2;
#endif
}

int local()
{
  return localValue();
}
