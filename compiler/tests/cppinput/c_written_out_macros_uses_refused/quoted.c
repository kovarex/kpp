#include "macros.h"

/* NAME(b) in an argument that QUOTE stringizes: C puts it in as written, "NAME(b)" */
const char *quoted(void)
{
    return QUOTE(NAME(b));
}
