/* A header two source files include, calling its own function: other.cpp defines a macro of its name after it. */
#pragma once

inline int twice(int value) { return value * 2; }
inline int quadruple(int value) { return twice(twice(value)); }
