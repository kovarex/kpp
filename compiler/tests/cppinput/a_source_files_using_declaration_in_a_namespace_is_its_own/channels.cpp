#include "layers.h"

namespace lib
{
using namespace anim;

int read()
{
  Layer layer;
  return scale(layer.strips());
}
}

int main() { return lib::read() == 15 && lib::imported() == 16 ? 0 : 1; }
