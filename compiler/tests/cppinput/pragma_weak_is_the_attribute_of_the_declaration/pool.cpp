#include "pool.h"

extern "C"
{
int pool_size(void) { return 5; }
int pool_trim(int bytes) { return bytes * 2; }
const char *pool_name(void) { return "pool"; }
int pool_count = 7;
int pool_limit = 9;
}
