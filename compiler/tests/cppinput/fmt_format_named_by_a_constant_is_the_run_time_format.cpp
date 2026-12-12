// cppinput: a format that names a constant of a literal's text (Blender's armature.cc: `constexpr const char
// *format_string = "unnamed.{:0>3}";` and `fmt::format(format_string, unique_index)`), which {fmt} reads when compiling,
// is the library's run-time format, std::formatRuntime(format_string, values...), which reads the same text when it
// runs; the constant stays, read, and an enumeration is its number, as format_as gave it to {fmt}. Before, the call
// stayed as it was, "'fmt' is not declared".
#include <string>
#include <string_view>

enum class Side { Left, Right };

int format_as(Side side) { return int(side); }

constexpr std::string_view bone_format = "{}.{}";

std::string unique_name(int unique_index)
{
  constexpr const char *format_string = "unnamed.{:0>3}";
  return fmt::format(format_string, unique_index);
}

int main()
{
  int failures = 0;
  if (unique_name(7) != "unnamed.007") ++failures;
  if (fmt::format(bone_format, "arm", Side::Right) != "arm.1") ++failures;
  return failures;
}
