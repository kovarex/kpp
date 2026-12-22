#include "shapes.h"
using namespace passing;
namespace own
{
  using namespace units;
  int here() { return scale(); }
}
int fromOther() { return own::here(); }
