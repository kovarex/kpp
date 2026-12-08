#ifndef LIB_H
#define LIB_H

#include <string.h>

/* (a header's macros that name a function, as bio_local.h's `#define UP_fclose fclose` off Windows: a system function
   and one of the library's) */
#define UP_strlen strlen
#define UP_update ctx_update

typedef struct ctx_st
{
  int n;
} CTX;

int ctx_update(CTX *c, const void *data, unsigned long len);
void *get_data(void);
int ctx_n(void);

#endif
