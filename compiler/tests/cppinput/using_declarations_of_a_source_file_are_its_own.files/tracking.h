/* The namespace whose names the case's using-declarations name. */
#pragma once
#include <cstdint>

namespace tracking {
struct Marker {
	int32_t frame = 1;
};

struct Region {
	int32_t width;
	int32_t height;
};

inline int32_t limit = 4;

inline int32_t clamp(int32_t value)
{
	return value < limit ? value : limit;
}
}
