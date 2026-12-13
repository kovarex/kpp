// cppinput: GNU's named variadic parameter (Blender's RNA_access.hh `#define RNA_warning(format, args...)
// _RNA_warning("%s: " format "\n", __func__, ##args)`) is the arguments from its place on, as __VA_ARGS__ is for `...`,
// and `, ##args` drops its comma where they are none. The conversion took `args...` for a parameter of another name: a
// use's arguments after the format were dropped and the body's `args` was written as it stands, `_RNA_warning("%s: "
// "..." "\n", __func__,args)`, which named whatever `args` the use's scope had (silently in a function with a local of
// that name, as Python's C API functions have), and a use with more arguments than parameters was not expanded.
#include "log.h"

int length(const char *text)
{
	int n = 0;
	while (text[n] != 0)
		++n;
	return n;
}

bool same(const char *a, const char *b)
{
	int n = 0;
	while (a[n] != 0 && a[n] == b[n])
		++n;
	return a[n] == b[n];
}

int count(const char *text) { return length(text); }
int count(const char *text, int a) { return length(text) + a; }
int count(const char *text, int a, int b) { return length(text) + a * b; }

#define TRACE(args...) count(args)
#define SPELLED(args...) #args
#define NOTE(format, rest...) count("args " format, ## rest)

int main()
{
	int args = 100; // a local of the parameter's name, which the expansion named
	int plain = WARN("x");
	int one = WARN("x", 3);
	int two = WARN("x", 3, 4);
	int traced = TRACE("abc", 2);
	int noted = NOTE("y", 1);
	const char *spelled = SPELLED(a, b);
	return plain == 10 && one == 13 && two == 22 && traced == 5 && noted == 7 && same(spelled, "a, b") && args == 100 ? 0 : 1;
}
