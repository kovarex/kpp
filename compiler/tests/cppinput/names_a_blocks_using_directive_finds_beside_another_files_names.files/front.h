#pragma once

namespace front {
enum class Level { DEEP = 1, LOW };
struct Range {
  int from = 0, to = 2;
};
template <typename T> struct Box {
  T v;
  int size() const { return 4; }
};
constexpr int LIMIT = 2;
inline int Scaled(int v) { return v + 500; }
inline int Scaled(double v) { return int(v); }
template <typename T> T Half(T v) { return v; }
inline int Weigh(long v) { return int(v) - 1; }
inline int Weigh(int v, int by = 1) { return v * by; }
}  // namespace front
