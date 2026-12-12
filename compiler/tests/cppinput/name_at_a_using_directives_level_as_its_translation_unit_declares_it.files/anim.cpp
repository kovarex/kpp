#include "anim.h"

namespace lib::anim {
int Frames(const Layer &layer, const Track &track)
{
  return layer.frames + track.frames;
}
}  // namespace lib::anim
