#pragma once
// text.h does not include this file: in C++ its calls find none of these, in kpp these before the ones they call.
namespace base::lib
{
template <class T> int lengthOf(const T&) { return 100; }
template <class T> int depthOf(const T&) { return 200; }
template <class T> int heightOf(T&) { return 400; }
}
namespace base::wide
{
template <class T> int widthOf(const T&) { return 300; }
template <class T> struct Four { T parts[4]; };
template <int I, class T> const T& partOf(const Four<T>& four) { return four.parts[I]; }
}
namespace base
{
using namespace base::wide;
}
