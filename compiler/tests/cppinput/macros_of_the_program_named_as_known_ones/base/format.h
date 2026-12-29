#pragma once

#include "scoped.h"

// The known one, its argument, after that #undef line.
#define FORMAT_STRING(string) string
inline int firstOf(FORMAT_STRING(const char* text), int otherwise) { return *text != 0 ? *text : otherwise; }
#undef FORMAT_STRING
