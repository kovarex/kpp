#pragma once

#include <string>

// A class with a constructor, one without, enumerators, constants, a function, a member, an alias and a namespace.
class RGB
{
public:
  RGB(int red, int green, int blue) : value(red * 100 + green * 10 + blue) {}
  int value;
};

// (one that windows.h's macro calls GetMonitorInfoA, in the whole conversion)
struct GetMonitorInfo
{
  explicit GetMonitorInfo(int index) : size(index * 3) {}
  int size;
};

enum Plane { NEAR = 3, FAR };

enum class Kind { TEXT, VOID, ENUM, FAILED };

const double M_PI = 3.25;

struct Range
{
  int WINAPI;
  int CALLBACK[2];
  int LOG_INFO(int value) const { return value + WINAPI; }
};

namespace LOG_DATA
{
  int count = 5;
}

int LOG_DEBUG(int value);

using REFIID = long;

template <class T, int NULLS> T verify(T value) { return value + NULLS; }
