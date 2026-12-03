#include <string.h>
#include "dyn.h"

static int count_name_of(char *name, const char *suffix)
{
  return (int)(strlen(name) + strlen(suffix));
}

static void fill_with(struct Buffer *buffer, char *text)
{
  strcpy(buffer->text, text);
}

#define SYM(rc, fn, params) DYNFN_##fn dyn_##fn = NULL;
#include "syms.h"

void dyn_load(void)
{
  dyn_count_name = count_name_of;
  dyn_fill = fill_with;
}
