#include "bke_bake.h"
#include "other.h"

namespace lib {
namespace bake = bke::bake;

int Other()
{
  bake::BakePath path;
  return path.depth;
}
}  // namespace lib
