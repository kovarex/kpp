#include "wide.h"
namespace outer::util::inner { static int hidden = 40; }
outer::util::Mode outer::util::modeOf(int value) { return value > 1 ? Mode::Two : Mode::One; }
int outer::util::pick(int value) { return value + inner::hidden; }
int outer::util::sizeOf(int value) { return value * 3; }
