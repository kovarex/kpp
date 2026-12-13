// cppinput: an object-like macro that is a namespace's name (glog's `#define MUTEX_NAMESPACE glog_internal_namespace_`
// and gflags' `#define MUTEX_NAMESPACE gflags_mutex_namespace`; gflags' `#define GFLAGS_NAMESPACE google`) is written out
// after `namespace` and before `::` as the definition each file reads there gives it, its own or that of a header it
// includes (second/flags.cpp's `using namespace MUTEX_NAMESPACE;`), or the macro's one definition where the file's
// includer gives it (second/util.h), in the code and in other macros' bodies (second/declare.h's FLAGS_COUNT). A
// definition that C++ does not read (first/shader.h's, under an #ifdef of a name nothing defines) changes no use, nor
// does a macro in a file that does not include its definition (`namespace detail` here). Until 2026-12-13 the namespaces
// kept the macro's names: the two libraries' Mutex classes were one namespace's, and their constants `const auto
// MUTEX_NAMESPACE = ...` two of one name.
#include "first/mutex.h"
#include "second/declare.h"

int first();

namespace detail
{
int one();
}

int main()
{
  Mutex mutex;
  return first() == 1 && mutex.Lock() == 1 && google_flags::flagCount() == 4 && FLAGS_NAMESPACE::flagCount() == 4 &&
                 FLAGS_COUNT() == 4 && detail::one() == 1
           ? 0
           : 1;
}
