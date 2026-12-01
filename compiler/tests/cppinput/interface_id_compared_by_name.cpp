// `riid == IID_IThing` in a COM object's QueryInterface, riid a REFIID (Unreal's FNLMEventListener): C++ compares
// the ids' values (guiddef.h's operator==), and the converter, which writes REFIID as C's `const IID*`, compares
// them by value, as it does `riid == __uuidof(IThing)`.
#include <string.h>
#include "ids.h"

int matches(REFIID riid)
{
  if (riid == IID_IThing)
    return 1;
  if (riid != IID_IOther)
    return 2;
  return 3;
}

int main()
{
  IID copy = IID_IThing;
  if (matches(copy) != 1)
    return 1;
  if (matches(IID_IOther) != 3)
    return 2;
  copy.Data1 = 7;
  if (matches(copy) != 2)
    return 3;
  return 0;
}
