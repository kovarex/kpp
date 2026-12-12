#pragma once

namespace lib::paint {
struct Brush {
  int size = 4;
};

int Size(const Brush &brush);
}  // namespace lib::paint
