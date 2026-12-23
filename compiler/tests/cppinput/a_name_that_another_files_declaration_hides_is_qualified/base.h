#pragma once
namespace geo
{
enum Kind { Line, Curve, Round };
struct Style
{
  static const int count = 9;
  int width = 5;
};
const int limit = 10;
int scaled(int value);
namespace shapes
{
int counted();
int drawn();
}
}
