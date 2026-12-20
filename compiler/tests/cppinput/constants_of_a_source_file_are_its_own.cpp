// A constant a source file declares at a namespace's scope without `static`, `const int DECIMALS = 7;`, has internal
// linkage ([basic.link] 3): another file's of the name is another constant, and a third file never finds it. Written
// private where another file spells the name. What an unnamed namespace's named namespaces declare is the file's own too.
// (OpenColorIO's `namespace DefaultValues { const int FLOAT_DECIMALS = 7; }` in 10 files, "declared here and at", and the
// constants of its GradingToneOpCPU.cpp's and GradingRGBCurveOpCPU.cpp's `namespace LogLinConstants`.)
#include "constants_of_a_source_file_are_its_own.h"

const int LIMIT = 100; // (found by third.cpp, in lib, in place of the header's OUTER::LIMIT's, were it the program's)

namespace lib {

namespace DefaultValues {
const int DECIMALS = 7;
constexpr const char* NAMES[] = {"a", "b"};
const char* const TITLE = "first";
}

extern const int SHARED;
const int SHARED = 40; // (external: the header's declaration is read here)

const int ONLY_HERE = 1; // (no other file names it: the program's)

namespace {

static constexpr int WIDTH = 4;

namespace Scale {
static constexpr int SHIFT = 2;
const int GAIN = WIDTH + SHIFT;
int scaled(int x) { return x * GAIN; }
struct Step {
  int by = GAIN;
};
}

int widen(int x) { return Scale::scaled(x) + Scale::Step().by; }

}

int first() {
  return DefaultValues::DECIMALS + DefaultValues::NAMES[1][0] - 'b' + DefaultValues::TITLE[0] - 'f' + ONLY_HERE + widen(1);
}

}

int main() {
  if (lib::first() != 20) return 1;
  if (lib::second() != 8 + 1 + 20) return 2;
  if (lib::third() != 41) return 3;
  return LIMIT == 100 ? 0 : 4;
}
