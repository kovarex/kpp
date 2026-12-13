#pragma once

// A library's mutex in a namespace that a macro names, as glog's src/base/mutex.h has it: its using-directive left for
// the includers, the macro undefined at the header's end.
#define MUTEX_NAMESPACE first_mutex_namespace

namespace MUTEX_NAMESPACE
{
class Mutex
{
public:
  int Lock() { return 1; }
};
}  // namespace MUTEX_NAMESPACE

using namespace MUTEX_NAMESPACE;

#undef MUTEX_NAMESPACE
