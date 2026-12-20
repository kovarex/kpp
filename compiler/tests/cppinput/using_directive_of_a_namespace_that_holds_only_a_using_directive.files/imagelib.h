#pragma once
namespace imagelib_3_4
{
enum PixelType { UINT = 0, HALF = 7 };
struct Header
{
  int size = 40;
};
inline int weight(double value) { return int(value) + 1; }
}
namespace imagelib
{
using namespace imagelib_3_4;
}
