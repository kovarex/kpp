// cppinput: an object-like macro whose whole text is a call of a function-like macro of another file whose text is
// spliced (a statement, here a static_assert) is written out at its uses, of which there are none: Blender's poison
// `#define U BLI_STATIC_ASSERT(false, "Global 'U' not allowed, only use arguments passed in!")` (BLI_assert.hh's macro),
// in a function and at namespace scope, after which only the function's arguments are read. Where the program has a
// function-like macro named static_assert too (a C header's, for C before C11), the text read as no call of a function,
// and the macro was the constant `const auto U = static_assert(...);`, a parse error.
#include "static_check.h"
#include "c_compat.h"

struct Preferences
{
	int flag = 1;
};

Preferences U;

namespace versioning {
#define U STATIC_ASSERT(false, "Global 'U' not allowed, only use arguments passed in!")

int flagOf(const Preferences* preferences)
{
	return preferences->flag;
}
#undef U
}

int read(const Preferences* preferences)
{
#define U STATIC_ASSERT(false, "Global 'U' not allowed, only use arguments passed in!")
#ifdef U
	/* Quiet warning. */
#endif
	return versioning::flagOf(preferences) + preferences->flag;
#undef U
}

int main()
{
	return read(&U) == 2 ? 0 : 1;
}
