#include "util/text.hpp"

int textLength(const char* text)
{
  int n = 0;
  while (text[n])
    ++n;
  return n;
}
