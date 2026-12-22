// (what a macro defined before the headers says to them, a header already read does not know)
#define PREFIX "de"
#include <string.h>
#include "prefixed.h"

int prefixed_defines(void)
{
  return (int)strlen(PREFIX);
}
