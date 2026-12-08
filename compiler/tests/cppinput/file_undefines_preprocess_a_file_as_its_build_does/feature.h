#pragma once

enum Shape
{
  Square,
  Circle,
#ifdef WITH_FEATURE
  Star,
#endif
  Count
};

enum class Mode : unsigned char
{
  Off,
#ifdef WITH_FEATURE
  Turbo,
#endif
  On
};

struct Settings
{
  int size = 0;
#ifdef WITH_FEATURE
  int extra = 3;
#endif
};

class Base
{
 public:
  int width() const { return 4; }
};

class Widget final : public Base
{
 public:
#ifdef WITH_FEATURE
  int depth() const { return 5; }
#endif
  int height() const { return 6; }
};

template<typename T> struct Box
{
  T value = T();
#ifdef WITH_FEATURE
  T spare = T(7);
#endif
};
