// A source file's using-declarations at the global namespace's scope, and in an anonymous namespace there, hold in its
// translation unit only, as its static names do; kpp's top-level one is the program's, so they are written private.
// Blender's libmv: intern/autotrack.cc's `using mv::Marker;` beside intern/reconstruction.cc's `using libmv::Marker;`
// ("'Marker' is declared here and at ..." while both were the program's), frame_accessor.cc's `using mv::Region;` in
// an anonymous namespace beside X11's Region. One that a header only the file includes names stays the program's, as
// a static does (table/weights.h's Weight); std's go, as before.
#include <cstdint>
#include <vector>
#include "tracking.h"

namespace local {
int32_t Weight(int32_t value)
{
	return value * 5;
}
}

using tracking::Marker;
using tracking::clamp;
using tracking::limit;
using local::Weight;
using std::vector;

#include "table/weights.h"

namespace {
using tracking::Region;

int32_t Area(const Region &region)
{
	return region.width * region.height;
}
}

int32_t OtherMarker();

int main()
{
	Marker marker;
	vector<int32_t> values = {clamp(9), limit, Weighted(2)};
	Region region{2, 3};
	return marker.frame == 1 && values[0] == 4 && values[1] == 4 && values[2] == 11 && Area(region) == 6 && OtherMarker() == 2 ? 0 : 1;
}
