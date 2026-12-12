/* Another source file, whose `using tracks::Marker;` names another Marker than the case's file. */
#include <cstdint>

namespace tracks {
struct Marker {
	int32_t frame = 2;
};
}

using tracks::Marker;

int32_t OtherMarker()
{
	return Marker().frame;
}
