#pragma once
// main.cpp does not include it.
namespace lib
{
int widthOf(double value);
int abs(double value);
Handle cosh(const Handle& handle);
const char* nameOf(int value);
int hashOf(const Handle& handle);
int markOf(int value);
int divideOf(int value);
// (these take what is not const better)
template <class T> int volumeOf(T& value) { return value.size + 500; }
template <class T> int areaOf(T& value) { return value.size + 600; }
namespace inner
{
int depthOf(double value);
int heightOf(double value);
int spanOf(int value);
}
}
int lineOf(int value);
