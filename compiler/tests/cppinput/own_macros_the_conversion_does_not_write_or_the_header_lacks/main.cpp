// cppinput: overrides/own-macros.txt names a library header's macros that have the names of the game's that the
// conversion writes by name. A name the conversion does not write by name, or one the header does not #define, is an
// error, so that the list says what the header has.
#include "util/logging.h"

int main()
{
  LOG(INFO) << "fine";
  return 0;
}
