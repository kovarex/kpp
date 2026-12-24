#pragma once

#define TOOL_MAJOR 3
#define TOOL_MINOR 1
#define TOOL_RELEASE

#define MAKE_VERSION_STRING2(a, b, c) #a "." #b #c
#define MAKE_VERSION_STRING(a, b, c) MAKE_VERSION_STRING2(a, b, c)
#define TOOL_VERSION_STRING MAKE_VERSION_STRING(TOOL_MAJOR, TOOL_MINOR, TOOL_RELEASE)
#define TOOL_INTRO "Tool " TOOL_VERSION_STRING " (example)"

// (an argument written as a string at the use itself is its own text, no macro's)
#define NAMED(N) #N ": " TOOL_VERSION_STRING
#define TOOL_NAMED NAMED(TOOL_MAJOR)

#define SUFFIX
#define LIBRARY_NAME "libtool" SUFFIX ".so." MAKE_VERSION_STRING2(2, 0, b)
