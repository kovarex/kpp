// A library that calls a function the program defines, and defines one of the C library's names itself.
#include <stdlib.h>
#include <string.h>

void freeInLibrary(void)
{
  void* volatile block = malloc(10);
  free(block);
}

char* _strdup(const char* text)
{
  size_t size = strlen(text) + 1;
  char* copy = malloc(size);
  memcpy(copy, text, size);
  copy[0] = '*';
  return copy;
}
