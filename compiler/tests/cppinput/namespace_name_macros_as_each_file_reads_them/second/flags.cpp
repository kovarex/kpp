#include "declare.h"
#include "mutex.h"
#include "util.h"

using namespace MUTEX_NAMESPACE;

namespace FLAGS_NAMESPACE
{
int flagCount()
{
  Mutex mutex;
  return mutex.Lock() + twice(1);
}
}
