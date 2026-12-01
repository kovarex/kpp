// A header using object-like macros that it neither defines nor includes: every source file that includes it has read
// the header defining them first, and C++ compiles its text with them. OpenTTD's stdafx.h, every .cpp file's first
// header, defines EMPTY_BASES (nothing but on MSVC), and pool_type.hpp, which many headers include, writes
// `struct EMPTY_BASES PoolID : PoolIDBase`. Converted once, a header gets those the converter writes out at their uses
// (nothing, a type, a string) under the rule that gives it the function-like macros it calls.
#include "stdafx.h"
#include "pool.h"
#include "user.h"

int otherValue();

int main()
{
  PoolID<int> id;
  id.value = 7;
  Holder holder;
  holder.value = 3;
  return id.value == 7 && holder.value + Invalid() == 2 && Greet()[6] == 't' && otherValue() == 9 ? 0 : 1;
}
