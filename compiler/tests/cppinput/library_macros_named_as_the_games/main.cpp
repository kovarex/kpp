// cppinput: a library's header whose macros have the names of the game's macros that the conversion writes by
// name (overrides/own-macros.txt): re2's util/logging.h, whose LOG(severity) streams into a message object, where
// the game's LOG calls Logging::log. They are the header's own, in it and in this file, which includes it: LOG is
// expanded as the header defines it, and LOG_ERROR and LOG_INFO with it (`LOG_ ## severity`), each message with the
// line of its use; the conversion's own LOG, `Logging::log(__FILE__, __LINE__, ...)`, is written nowhere.
#include "util/logging.h"

int main()
{
  LOG(ERROR) << "bad " << 3;
  LOG(INFO) << "fine";
  return logged == "E10 bad 3|I11 fine|" ? 0 : 1;
}
