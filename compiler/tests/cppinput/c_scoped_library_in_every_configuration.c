/* cppinput: a scoped library's names are qualified in a user's code (--convert-library), also those its interface
   declares for one configuration: the library counting, c_scoped_library_in_every_configuration.uses\counting\, as a
   conversion merged from Windows' and Linux's writes it (opus's opus_types.kpp and opus_defines.kpp): counting_int
   declared by a `when` for each platform, and COUNTING_START right after a namespace's `if constexpr`. The converter
   read the interface with no configuration, so both were errors to it, and it lost the declarations: the uses stayed
   bare, and the build said `'counting_int' is not declared`. */
#include "counting.h"

int main(void)
{
  counting_int value = COUNTING_START;
  value = counting_next(value);
  return value == COUNTING_START + COUNTING_STEP ? 0 : 1;
}
