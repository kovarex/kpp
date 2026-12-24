#include "base.h"
#include <cstdio>
#define WIDTH(x) x().width
#define NAME(x) #x
namespace geo
{
int scaled(int value) { return value * 2; }
namespace shapes
{
using Function = int (*)(int);
int applied(Function function) { return function(5); }
struct Frame
{
  struct Style { int width = 6; };
  Style own;
  int limit;
  Frame();
  int wide() const;
  struct Inner
  {
    int both() const { return Style().width + 1; }
  };
};
Frame::Frame() : limit(8) {}
int Frame::wide() const
{
  Style style;
  return style.width + own.width + limit;
}
template <class Style> int widthOf(Style style) { return style.width; }
int capped(int limit) { return limit; }
int counted()
{
  Style style;
  struct Style other;
  printf("%d %d %d %d %d\n", style.width, other.width, limit, Style::count, applied(scaled));
  printf("%d %d %d %d %d\n", Frame().wide(), Frame::Inner().both(), widthOf(style), capped(3), WIDTH(Style));
  return int(sizeof(NAME(Style)));
}
}
}
