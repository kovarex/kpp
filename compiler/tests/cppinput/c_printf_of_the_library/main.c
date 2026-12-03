#include <string.h>
#include "library_printf.h"

int main(void)
{
  const char *line = "50%off\tcookie";
  char text[100];
  FILE *f = tmpfile();
  if (!f)
    return 2;
  /* (a % in the text of a %s is no conversion: the library's fprintf prints it as it is) */
  fprintf(f, "%s\n", line);
  fprintf(f, "%d%%\n", 7);
  rewind(f);
  if (!fgets(text, sizeof(text), f) || strcmp(text, "50%off\tcookie\n") != 0)
    return 3;
  if (!fgets(text, sizeof(text), f) || strcmp(text, "7%\n") != 0)
    return 4;
  fclose(f);
  printf("%s=%d;", "count", 2);
  return library_calls == 3 && strcmp(library_text, "count=2;") == 0 ? 0 : 1;
}
