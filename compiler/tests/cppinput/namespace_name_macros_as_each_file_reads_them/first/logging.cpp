#include "mutex.h"
#include "shader.h"

namespace detail
{
int one() { return 1; }
}

int first()
{
  Mutex mutex;
  return mutex.Lock() * detail::one();
}
