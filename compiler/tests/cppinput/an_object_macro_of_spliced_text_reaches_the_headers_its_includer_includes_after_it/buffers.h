// A header of the module that includes none of its configuration: the module's header includes it after config.h.
#pragma once
#include <cstdint>

struct Packet
{
  ALIGN16 float lanes[4];
};

inline bool alignedOnTheStack()
{
  ALIGN_MAX unsigned char bytes[64] = {0};
  return reinterpret_cast<std::uintptr_t>(bytes) % MAX_STATIC_ALIGN == 0;
}

inline int sumOfEvenBelowTen(int n)
{
  int sum = 0;
  for (int i = 0; i < n; ++i)
  {
    if (i % 2 != 0)
      SKIP_ODD;
    if (i >= 10)
      STOP_AT_TEN;
    sum += i;
  }
  return sum;
}

inline void passOn(int code)
{
  try
  {
    if (code != 0)
      throw code;
  }
  catch (int)
  {
    RETHROW;
  }
}

inline void clear(int& value)
{
  if (value == 0)
    DONE;
  value = 0;
}
