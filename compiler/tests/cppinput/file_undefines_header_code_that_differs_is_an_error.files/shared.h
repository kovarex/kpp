#pragma once

inline int scale(int x)
{
#ifdef WITH_FEATURE
  return x * 2;
#else
  return x;
#endif
}
