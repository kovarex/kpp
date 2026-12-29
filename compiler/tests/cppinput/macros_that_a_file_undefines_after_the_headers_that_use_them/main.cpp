// cppinput: a library's helper macros that it undefines at its end, after its own headers have used them (toml++, as
// many libraries), and the macros that a file defines for the header that it includes next and undefines after it
#include "library/library.h"
#define TABLE_SIZE 3
#define TABLE_TEXT "ab"
#include "table.h"
#undef TABLE_SIZE
#undef TABLE_TEXT
#define TABLE_SIZE 5

#ifdef LIBRARY_LIMIT
#error LIBRARY_LIMIT is defined
#endif

int other();

int main()
{
  if (library::limit() != 12)
    return 1;
  if (library::twice(4) != 8 || library::twice(200) != 400 || library::failed != 1)
    return 2;
  if (library::first_id != 2)
    return 3;
  if (library::nameSize() != 7)
    return 4;
  if (library::big() != 1 || library::enabled() != 7)
    return 5;
  if (library::Box<short>(3).size() != 14)
    return 6;
  if (other() != 42)
    return 7;
  Table table;
  if (table.size() != 3 || sizeof(table) != 3 * sizeof(int) || table.textSize() != 3)
    return 8;
  return TABLE_SIZE == 5 ? 0 : 9;
}
