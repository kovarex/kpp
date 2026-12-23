// cppinput: a macro that is a namespace's name, named before `::` alone (glog's config.h `#define GOOGLE_NAMESPACE google`, whose
// logging.cc has `GOOGLE_NAMESPACE::GLOG_ERROR` in the arguments of a macro): the namespace's name at each use, in code and in
// another macro's text, and no constant of it, which named no value. One whose text is a class's name is an alias as before.
#include <cstdio>

#define LIBRARY_NAMESPACE library
#define LIBRARY_ROW library::Row

namespace library
{
enum Severity
{
  Info,
  Error = 2,
};
struct Row
{
  static int size() { return 7; }
};
int twice(int x) { return x * 2; }
}

#define DEFINE_LEVEL(name, value) const int level_##name = value
#define CALL_TWICE(x) LIBRARY_NAMESPACE::twice(x)

DEFINE_LEVEL(threshold, LIBRARY_NAMESPACE::Error);

using LIBRARY_NAMESPACE::Severity;

int main()
{
  Severity s = LIBRARY_NAMESPACE :: Error;
  const int called = CALL_TWICE(4), size = LIBRARY_ROW::size();
  printf("%d %d %d %d\n", int(s), level_threshold, called, size);
  return s == level_threshold && called == 8 && size == 7 ? 0 : 1;
}
