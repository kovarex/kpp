// cppinput: a fmt::join's elements are written as {fmt} writes them, each as a `{}` field of it: an enumeration's is its
// number, which the program's format_as gives {fmt}, where std::join alone writes an enumeration's name, so its join is
// std::join(range, separator, [](const auto& x) { return i32(x); }); of a std::vector, a std::set and a std::array, in
// fmt::format and in fmt::to_string(fmt::join(range, separator)) (Blender's gpu shaders and keymaps), which is
// std::toString(std::join(...)) as fmt::to_string(fmt::ptr(p)) is std::toString(std::pointer(p)). Texts and numbers are
// std::join's own elements.
#include <array>
#include <set>
#include <string>
#include <vector>

enum class Mode { Idle, Busy, Lost };

int format_as(Mode mode) { return int(mode); }

int main()
{
  std::vector<Mode> modes = {Mode::Idle, Mode::Busy};
  std::set<Mode> kinds = {Mode::Lost, Mode::Busy};
  std::array<Mode, 2> pair = {Mode::Busy, Mode::Idle};
  std::vector<std::string> names = {"a", "b"};
  std::vector<int> counts = {3, -4};
  Mode *nothing = nullptr;
  int failures = 0;
  if (fmt::format("{}", fmt::join(modes, ",")) != "0,1")
    ++failures;
  if (fmt::format("[{}] {}", fmt::join(kinds, ", "), fmt::join(pair, "")) != "[1, 2] 10")
    ++failures;
  if (fmt::to_string(fmt::join(modes, "")) != "01")
    ++failures;
  if (fmt::to_string(fmt::join(names, "-")) != "a-b")
    ++failures;
  if (fmt::format("{} {}", fmt::join(counts, "/"), fmt::join(names, "")) != "3/-4 ab")
    ++failures;
  if (fmt::to_string(fmt::ptr(nothing)) != "0x0")
    ++failures;
  return failures;
}
