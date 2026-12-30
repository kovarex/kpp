#include "units.h"
int rounded(Length l) { return (l.millimetres + 500) / 1000; }
int rounded(double metres) { return int(metres + 0.5); }
