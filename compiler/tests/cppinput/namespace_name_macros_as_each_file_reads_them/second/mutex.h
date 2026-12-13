#pragma once

// Its mutex, as gflags' src/mutex.h has it: the same macro's name for another namespace, left defined for the includers.
#define MUTEX_NAMESPACE second_mutex_namespace

namespace MUTEX_NAMESPACE
{
class Mutex
{
public:
  int Lock() { return 2; }
};
}  // namespace MUTEX_NAMESPACE
