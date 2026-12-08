#pragma once

inline int counter = 0;

inline int next_id()
{
  return ++counter;
}

#define NEXT_ID_FROM(base) (next_id() + (base))
