#pragma once

namespace lib::draw {
struct Pass {
  int items = 3;
};
}

namespace lib::eevee {
using namespace draw;
struct Volume {
  Pass pass;
};
}
