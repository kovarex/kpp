#include <stdlib.h>
#include "include/t.h"
struct rsa_st { int x; };
static struct rsa_st one;
int use1(void) { return one.x; }
int set1(struct rsa_st *k) { return k->x; }
void die(const char *m) { (void)m; abort(); }
