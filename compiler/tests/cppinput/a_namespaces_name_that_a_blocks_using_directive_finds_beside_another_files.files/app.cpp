#include "sound.h"

namespace app {
namespace variables {
int volume = 4;
int Scaled(int by)
{
  return volume - by;
}
}  // namespace variables

int Level()
{
  return variables::Scaled(0);
}
}  // namespace app
