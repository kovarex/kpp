// cppinput: an #include of a macro (C's computed include) includes the header the macro's body names there, through a
// macro of another such macro's name in turn: Blender's FreeType code, `#include FT_FREETYPE_H` after ft2build.h, whose
// macros name FreeType's headers, and `#include BLI_SYSTEM_PID_H`, which BLI_system.h defines as <unistd.h> or
// <process.h> by platform. It imports as an #include of that name would. The converter took the line for a header it did
// not know and removed it, and the header's names were not declared: FT_Face, FT_LOAD_NO_BITMAP, getpid.
#include "locale_headers.h"
#include HEADER_OF_LOCALES

int main()
{
	const lconv *numbers = localeconv();
	return numbers->decimal_point[0] == '.' ? 0 : 1;
}
