#include "include/p.h"
#define COMMON PARAM_uint("x", NULL)
static const PARAM table[] = { COMMON };
const PARAM *get(void) { return table; }
