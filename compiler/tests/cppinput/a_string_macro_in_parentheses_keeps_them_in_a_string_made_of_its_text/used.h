#pragma once

#define TEXT_OF(x) #x
#define SPELL(x) TEXT_OF(x)

inline int length_of(const char* text)
{
  int n = 0;
  while (text[n])
    ++n;
  return n + 2;
}

inline int in_header() { return length_of(SPELL(GREETING)) * 100 + int(sizeof(GREETING)); }
