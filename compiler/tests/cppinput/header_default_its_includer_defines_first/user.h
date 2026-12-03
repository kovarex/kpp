// A header that includes level.h, which main.cpp includes before it: C++ skips that #include in main.cpp, where LEVEL
// keeps main.cpp's 0, and the converter's preprocessing of the header alone has level.h's 1. The converter
// preprocesses it again at main.cpp's #include, as C++ does there; its lines use LEVEL nowhere, so its one conversion
// is main.cpp's too.
#pragma once
#include "level.h"

int userLevel();
