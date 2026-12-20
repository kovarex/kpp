#include "constants_of_a_source_file_are_its_own.h"

namespace lib {

namespace DefaultValues {
const int DECIMALS = 8;
constexpr const char* NAMES[] = {"c"};
const char* const TITLE = "second";
}

namespace {

constexpr int WIDTH = 5;

namespace Scale {
const int SHIFT = 5;
const int GAIN = WIDTH * 2;
int scaled(int x) { return x * GAIN; }
struct Step {
  int by = GAIN;
};
}

}

int second() {
  return DefaultValues::DECIMALS + DefaultValues::NAMES[0][0] - 'b' + DefaultValues::TITLE[0] - 's' + Scale::scaled(1) + Scale::Step().by;
}

}
