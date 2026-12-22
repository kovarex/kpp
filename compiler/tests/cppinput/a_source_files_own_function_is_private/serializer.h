#pragma once
#include "lib.h"
namespace lib::inner
{
template <class T> struct Serializer
{
  // The type of value is known only where the class is instantiated.
  static int size(T value) { return bitsNeeded(value); }
};
}
