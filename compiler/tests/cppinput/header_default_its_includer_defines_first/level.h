// A default its includers may give first: C++ skips this #define where an includer has LEVEL, which goes on with its
// own value. The converter preprocesses the header once, without LEVEL; at main.cpp's #include it preprocesses it
// again as C++ does there, and main.cpp goes on with C++'s macros. Its code uses LEVEL nowhere, so its one conversion
// is each includer's.
#pragma once
#ifndef LEVEL
#define LEVEL 1
#endif

int helperLevel();
