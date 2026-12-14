// The library's symbolizer, which includes raw_logging.h at its top level and opens its namespace by config.h's macros,
// a block opened in each branch of an #if group inside it (glog's symbolize.cc): the braces it opens and closes are
// read as C++ reads one branch of the group, so that the namespace closes where it does in C++ and the #include lines
// above it read at the top level.
#include "config.h"
#include "raw_logging.h"

_START_LOGS_NAMESPACE_

int symbolized(int pc)
{
  int found = 0;
#if defined(PRINT_UNSYMBOLIZED_STACK_TRACES)
  {
    found = -1;
#else
  if (pc >= 0)
  {
    found = pc + raw_logged(LOG_WARNING);
#endif
  }
  return found;
}

_END_LOGS_NAMESPACE_
