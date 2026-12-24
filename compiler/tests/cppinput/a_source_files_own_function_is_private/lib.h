#pragma once
namespace lib
{
template <class T> int bitsNeeded(T value) { return value ? 1 : 0; }
class Handle
{
public:
  explicit Handle(int value) : value(value) {}
  // Defined in shapes.cpp, and found only by an argument of the class.
  friend int openedOf(const Handle& handle);
  int value;
};
int shapes();
int vectors();
}
int openedOf(int value);
// Declared where a file that includes this one, or a system header, defines a macro: code that the conversion skips.
#ifdef LIB_WITH_SPARES
int sparesOf(int value);
#endif
#ifdef CHAR_BIT
namespace lib
{
int bitsOf(int value) noexcept;
}
#endif
#define DECLARED_BY_A_MACRO(name) int name()
#define DECLARED_IN_PAIRS(first, second) \
  int first(); \
  int second();
