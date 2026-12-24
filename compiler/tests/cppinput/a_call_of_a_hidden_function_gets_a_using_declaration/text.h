#pragma once
#include "lengths.h"
namespace own
{
struct Word { int size; };
inline int lengthOf(const Word& word) { return word.size + 10; }
inline int widthOf(const Word& word) { return word.size + 20; }
struct Line : Text { int count; };
}
namespace base::lib
{
template <class T> int twice(const T& value)
{
  // C++ finds the global functions, and own's by an argument of the instance: a qualified call would lose own's.
  return 2 * lengthOf(value);
}
template <class T> int once(const T& value) { return lengthOf(value); }
template <class T> int both(const T& value)
{
  int first = lengthOf(value) + depthOf(value);
  return first + lengthOf(value);
}
template <class T> struct Holder
{
  T value;
  int length() const { return lengthOf(value); }
  int choose(int which) const;
};
template <class T> int Holder<T>::choose(int which) const
{
  switch (which)
  {
    case 0: return 0;
    case 1:
    {
      return lengthOf(value);
    }
    default: return lengthOf(value) + which;
  }
}
template <class T> int inner(const T& value)
{
  if (value.size > 0)
  {
    auto length = [](const T& of) { return lengthOf(of); };
    for (int i = 0; i < 1; ++i)
      return length(value) + lengthOf(value);
  }
  return 0;
}
// (beside base's, a directive of others.h finds another in kpp)
template <class T> int wide(const T& value) { return widthOf(value); }
// (the type of the argument is known: the call is written qualified)
inline int known(const Text& text) { return lengthOf(text); }
// (and here too, but its class declares a friend of the name, which a qualified call would not find)
inline int friendly(Page page) { return heightOf(page); }
// (in no function's body, and left as it is: the function of others.h beside base's takes others.h's class alone, whose
// instances find it in C++ too)
template <class T> concept Parted = requires(const T& value) { partOf<0>(value); };
// (a function's own declaration in the block, a parameter and a member of the class are what C++ finds)
template <class T> int local(const T& value)
{
  auto lengthOf = [](const T& of) { return of.size + 50; };
  return lengthOf(value);
}
template <class T> struct Member
{
  int lengthOf(const T& of) const { return of.size + 60; }
  int length(const T& of) const { return lengthOf(of); }
};
}
