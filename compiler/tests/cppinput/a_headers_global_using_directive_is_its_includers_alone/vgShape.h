#pragma once
#include "vgCommon.h"

// a header that reads the directive through the one it includes
struct Shape {
  Matrix transform = VG_IDENTITY;
  Result result = Result::Success;
  int scaled(int scale) const { return scale + 1; }
};
