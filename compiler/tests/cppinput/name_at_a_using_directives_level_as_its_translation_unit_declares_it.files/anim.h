#pragma once

namespace lib {
struct Layer;

struct Track {
  int frames = 1;
};
}  // namespace lib

namespace lib::anim {
struct Layer {
  int frames = 2;
};

int Frames(const Layer &layer, const Track &track);
}  // namespace lib::anim
