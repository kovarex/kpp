#pragma once
#include "base.h"
namespace geo::shapes
{
struct Style
{
  static const int count = 19;
  int width = 15;
};
const int limit = 20;
int scaled(int value);
}
