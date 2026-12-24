#include "light_probe.h"
#include "shapes.h"

namespace lib {
namespace eevee {
struct Bake {
  Volume volume;
  int samples = 4;
};
}
using namespace lib::eevee;

int baked()
{
  Bake bake;
  return bake.samples + bake.volume.pass.items;
}
}
