#pragma once

#include <cmath>
#include <string>

inline std::string logged;

inline int note(int value, const char* text)
{
  logged += text;
  logged += ";";
  return value;
}

// As a function, a statement, a text, a number and a declaration, each of another meaning than the known one's.
#define LOG_DEBUG(x) note((x), "debug")
#define LOG_ERROR(x) \
  do \
  { \
    note((x), #x); \
  } while (false)
#define TEXT(x) "<" x ">"
#define _T(x) "<" x ">"
#define RGB(r, g, b) ((r) * 100 + (g) * 10 + (b))
#define NEAR 0.25f
#define FAR 100.5f
#define VOID 7
#define ENUM(name, first, second) enum class name { first = 3, second }

// The known one's own text, written otherwise, and one that C++ reads only where <cmath> has none.
#define M_PI_2 (1.5707963267948966192313216916398)
#ifndef M_PI
#define M_PI 3.14
#endif
#define FAILED(hr) (((HRESULT)(hr)) < 0)
