#include "anim_intern.h"
#include "keyframing.h"

namespace lib::ed::anim {
int key(int frame) { return frame + 100; }
int pose(int frame) { return lib::anim::key(frame) + 1000; }
}  // namespace lib::ed::anim
