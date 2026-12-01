/* The library's interface, which every source file reads first (squirrel.h). */
#pragma once

#define IS_COUNTED(type) ((type) & 8)
#define RAW_INIT() { raw = 0; }
