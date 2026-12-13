// cppinput: an object-like macro whose text names the place of its use (__FILE__, __LINE__), in its own words or
// through a macro it names or calls, is written out at its uses, which give it their file and line, as C's preprocessor
// expands it at each (Blender's BLI_utildefines.h `#define AT __FILE__ ":" STRINGIFY(__LINE__)`, glog's
// LOG_OCCURRENCES, a local's name made of its line). The conversion made a constant of the #define's line (`const auto
// LINE_TEXT = "" "" "7";`) or left a TODO line (AT, WHERE), whose uses named nothing declared. A stringized __LINE__
// keeps its text (LINE_WORD, "__LINE__"), and so does a name pasted with it in one step (C's `count___LINE__`): a macro
// written out at its uses had its line put into the literal and into the name.
#include "where.h"

#define OWN_LINE STRINGIFY(__LINE__)

static int differ(const char *a, const char *b)
{
	int n = 0;
	while (a[n] != 0 && a[n] == b[n])
		++n;
	return a[n] != b[n];
}

int main()
{
	int failures = differ(AT, __FILE__ ":22");
	failures += differ(WHERE, __FILE__ ":23");
	failures += differ(LINE_TEXT, "24");
	failures += differ(OWN_LINE, "25");
	failures += differ(LINE_WORD, "__LINE__");
	int LOCAL_NAME = 3; failures += count_27 != 3 || LOCAL_NAME != 3;
	int NAME_PASTED_ONCE = 4; failures += count___LINE__ != 4 || NAME_PASTED_ONCE != 4;
	return failures;
}
