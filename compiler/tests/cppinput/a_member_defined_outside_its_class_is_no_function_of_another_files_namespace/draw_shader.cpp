#include "shapes.h"

// (a namespace of the class's name)
namespace lib {
namespace draw::Shader {
struct Cache {
  int entries = 4;
};
}
using namespace lib::draw::Shader;

int cached()
{
  return Cache().entries;
}
}
