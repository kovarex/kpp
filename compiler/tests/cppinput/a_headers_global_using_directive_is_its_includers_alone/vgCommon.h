#pragma once
#include "vg.h"

// ThorVG's tvgCommon.h: the namespace opened at file scope for every file that includes it
using namespace vg;

#define VG_IDENTITY identity()

inline float trace(const Matrix &m) { return m.e11 + m.e22; }
