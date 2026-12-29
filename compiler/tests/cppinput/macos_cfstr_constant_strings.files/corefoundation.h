// A stand-in of the macOS SDK's CoreFoundation/CFString.h, which a converted program would import (cppinput runs on
// Windows too): CFSTR("text"), a CFStringRef of a literal, is its function __CFStringMakeConstantString where clang's
// builtin is not, which gives the same string for the same text each call (here of a table of four).
#pragma once

struct __CFString
{
	const char* text;
};

typedef const struct __CFString* CFStringRef;

inline bool sameText(const char* a, const char* b)
{
	while (*a != 0 && *a == *b)
	{
		++a;
		++b;
	}
	return *a == *b;
}

inline CFStringRef __CFStringMakeConstantString(const char* cStr)
{
	static __CFString strings[4];
	static int count = 0;
	for (int i = 0; i < count; ++i)
		if (sameText(strings[i].text, cStr))
			return &strings[i];
	strings[count].text = cStr;
	return &strings[count++];
}

// (the SDK's is `("" cStr "")`; any text but the one that the conversion has is a macro of the program's own, which keeps it)
#define CFSTR(cStr) __CFStringMakeConstantString(cStr)
