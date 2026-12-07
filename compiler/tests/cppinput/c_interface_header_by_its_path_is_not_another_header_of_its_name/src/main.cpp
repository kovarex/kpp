/* A line of c-headers.txt that gives a header by its path (include/thing/version.h, a C library's interface, imported)
   is that header, not every header of its name: Blender's conversion lists sys/types.h, and its includes of the C++
   headers <opensubdiv/sdc/types.h> and <pxr/usd/sdf/types.h> were imports of C headers, which no include directory
   has: kpp's whole C import of the program failed. An include of another library's version.h, a header the conversion
   does not have, is removed, as any such include is. */
#include <thing/version.h>
#include <gadget/version.h>

int main()
{
  return THING_VERSION == 3 ? 0 : 1;
}
