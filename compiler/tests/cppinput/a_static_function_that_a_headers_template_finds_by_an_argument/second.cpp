#include "shared.h"
static unsigned weigh(const Shared& s) { return unsigned(s.id) * 3; }
int second() { return int(weigh(Shared{3})); }
