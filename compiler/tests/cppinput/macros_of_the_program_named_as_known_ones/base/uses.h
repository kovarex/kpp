#pragma once

// (without an #include of macros.h, whose macros these are)
inline float depthOf(int plane) { return plane == 1 ? NEAR : FAR; }

inline int twice(int value) { return RGB(0, 0, value) + LOG_DEBUG(value); }
