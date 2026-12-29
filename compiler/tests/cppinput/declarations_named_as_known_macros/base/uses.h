#pragma once

// (without an #include of names.h, which declares these)
inline int isNear(Plane plane) { return plane == NEAR; }

inline RGB gray(int value) { return RGB(value, value, value); }
