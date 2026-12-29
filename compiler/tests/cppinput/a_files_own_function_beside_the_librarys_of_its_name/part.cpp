#include <algorithm>

static double min(double a, double b) { return (a < b ? a : b) + 200; }
int part() { return min(1.5, 2.5) == 201.5 && std::min(3, 4) == 3 ? 0 : 4; }
