#include "lib.h"
using namespace lib;

int direct() { return max(3, 4) == 104 && max(1.5, 2.5) == 2.5 && abs(-2.5) == 2.5 && abs(Vec{-1}).x == 11 ? 0 : 7; }
