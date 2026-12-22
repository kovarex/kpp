#pragma once
// The functions that the calls of text.h find: the global ones, and base's for those that are in base.
struct Text { int size; };
inline int lengthOf(const Text& text) { return text.size; }
template <class T> int lengthOf(const T* values) { return values ? 1 : 0; }
inline int lengthOf(int value) { return value; }
namespace base
{
template <class T> int depthOf(const T& value) { return value.size + 1; }
inline int widthOf(const Text& text) { return text.size + 2; }
}
// The parts of a value: the functions of base's templates that take one's instances find themselves by their argument.
namespace base
{
template <int I, class T> int partOf(const T& value) requires requires { value.size; } { return value.size + I; }
}
// A friend that its class alone declares, which only an argument of the class finds, beside a global function.
struct Page
{
  int size;
  friend int heightOf(const Page& page) { return page.size + 30; }
};
inline int heightOf(const Text& text) { return text.size + 40; }
