// Macros its includer chooses (FAST): the converter preprocesses the header once, without FAST, as other.cpp includes
// it, and converts STEP as 1, where main.cpp, which defines FAST first, has 2, in its own code and in stepped's.
#pragma once
#ifdef FAST
#define STEP 2
#else
#define STEP 1
#endif

inline int stepped(int x)
{
  return x + STEP;
}
