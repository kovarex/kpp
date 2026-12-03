#include "taking.h"
#include "offset.h"

int main(void)
{
  int values[4] = {0, 1, 2, 3};
  ELEMENT* taken;
  /* (the type is a macro's use, ELEMENT, whose mark the conversion writes inside TAKE's, the cast's star right
     after it: the only text that differs between the platforms in this file) */
  TAKE(taken, values, ELEMENT);
  return *taken == offset() ? 0 : 1;
}
