// A source file's `static` functions and variables, and its anonymous namespace's names, that a header only it
// includes names stay global, their `static` gone, where no other file spells them: C++ compiles the header's text
// in the file, and kpp's header is a file of its own, from which the file's private names are hidden. OpenTTD's
// table/settings.h, which settings_table.cpp includes, declares and names its callbacks (63 errors
// "'SettingHelpWallclock' is private to settings_table.kpp"), table/newgrf_debug_data.h newgrf_debug_gui.cpp's
// GetInspectWindowNumber (9). A static no header names is private, as before, and one the file's own header names.
#include <cstdint>

static int32_t _scale = 3;

namespace {
int32_t Offset(int32_t value)
{
	return value + 10;
}
}

#include "table/callbacks.h"
#include "static_named_by_a_header_only_its_file_includes.h"

static int32_t Doubled(int32_t value)
{
	return value * 2;
}

static int32_t Tripled(int32_t value)
{
	return value * _scale;
}

static int32_t PlusOne(int32_t value)
{
	return value + 1;
}

int main()
{
	int32_t sum = 0;
	for (const Callback &callback : _callbacks) sum += callback.apply(PlusOne(callback.base));
	return sum == 4 + 9 && Scaled(2) == 16 && PlusTwo(1) == 3 ? 0 : 1;
}
