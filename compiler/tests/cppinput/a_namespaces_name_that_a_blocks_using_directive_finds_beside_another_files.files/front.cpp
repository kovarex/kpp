#include "sound.h"

namespace front {
namespace variables {
int volume = 3;
struct Range {
  int from = 0, to = 2;
};
int Scaled(int by)
{
  return volume + by;
}
namespace deeper {
int volume = 30;
}
}  // namespace variables

int Level()
{
  return variables::Scaled(0) + variables::Range().from + variables::deeper::volume - 30;
}
}  // namespace front
