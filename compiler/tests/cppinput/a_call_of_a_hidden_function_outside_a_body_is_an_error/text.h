#pragma once
#include "lengths.h"
namespace own
{
struct Word { int size; };
inline int depthOf(const Word& word) { return word.size + 2; }
}
namespace lib
{
template <class T> struct Sized
{
  // C++ finds the global lengthOf, and one by an argument of the instance: a qualified call would lose that one, and a
  // using-declaration has no block to stand in.
  explicit Sized(const T& value) : size(lengthOf(value)) {}
  int size;
};
struct Deep
{
  // (own's by the argument, beside the global one)
  explicit Deep(const own::Word& word) : depth(depthOf(word)) {}
  int depth;
};
}
