// A header that one source file includes is compiled with the macros that file defines before including it, its own
// #defines before that line and those of the headers it includes before it (OpenTTD's table/heightmap_colours.h,
// which uses smallmap_gui.cpp's MKCOLOUR, and the settings table, which uses saveload.h's SLE_OBJECT_ADDRESS, as
// settings.cpp includes it): 992 errors in converted OpenTTD ("'MKCOLOUR' is not declared").
#include <cstdint>
#include "helpers.h"

#define MKCOLOUR(x) ((x) & 0xFFFF)
#include "table/colours.h"
#undef MKCOLOUR

int main()
{
	return _colours[0] == 0x0304 && _colours[1] == 0x0E10 ? 0 : 1;
}
