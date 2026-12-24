#include "shapes.h"

namespace {
using namespace shapes;

int Side(const Square& s) { return 10 * s.side; }
const int limit = 40;
struct Own { };
}

int OthersSide() { return Side(Square()) + limit; }
