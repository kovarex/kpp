#pragma once

namespace sound {
enum class Level { LOW = 3, DEEP };
struct Range {
  int to = 9;
};
template <typename T> struct Box {
  T v;
  int size() const { return v; }
};
constexpr int LIMIT = 20;
inline int volume = 7;
inline int Scaled(double v) { return int(v * 2) + 100; }
template <typename T> T Half(T v) { return v / 2 + 1; }
inline int Weigh(int v) { return v + 10; }
}  // namespace sound
namespace front {
int Known();
}
