#pragma once

namespace lib
{
namespace pencil
{
struct Frame
{
  int number = 4;
};
struct Layer
{
  Frame frame;
  int frames() const { return frame.number; }
};
inline int scale(int x) { return 2 * x; }
}
namespace anim
{
struct Layer
{
  int count = 5;
  int strips() const { return count; }
};
inline int scale(int x) { return 3 * x; }
}

int imported();
int read();
}
