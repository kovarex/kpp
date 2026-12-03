#include <stdio.h>
#include "dyn.h"

void dyn_load(void);

int main(void)
{
  struct Buffer buffer;
  int failures = 0;
  dyn_load();
  failures += dyn_count_name("name", "s") != 5;
  dyn_fill(&buffer, "text");
  failures += buffer.text[0] != 't' || buffer.text[4] != 0;
  printf("%d\n", failures);
  return failures;
}
