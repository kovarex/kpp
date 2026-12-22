#pragma once
#include "lib.h"
using namespace units;
using namespace fine;
inline int viewed(const Board& board) { return board.cells * scale() + step(); }
namespace view { using namespace units; inline int half() { return scale() / 2; } }
int fromOther();
