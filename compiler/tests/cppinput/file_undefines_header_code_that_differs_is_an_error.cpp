// cppinput: a header that files with a predefine and files whose build lacks it (overrides/file-undefines.txt) both
// include is converted with it, once; where it differs in a function's lines (shared.h's scale) or in a macro that a
// file without the predefine uses (bounds.h's LIMIT, in lacking.cpp), the conversion would differ from that file's
// build, an error. (A class's or an enum's members may differ so: file_undefines_preprocess_a_file_as_its_build_does.)
#include "bounds.h"
#include "shared.h"

int lacking();

int main()
{
  return scale(1) == 2 && LIMIT == 10 && lacking() == 6 ? 0 : 1;
}
