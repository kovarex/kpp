// cppinput: a statement macro written out at its uses writes its {fmt} calls as pieces, as a function-like macro's
// expansion does (Blender's rna_color.cc COLRAMP_GETPATH, a block whose `path = fmt::format("{}.elements[{}]",
// texture_path, index);` stayed as written, "'fmt' is not declared").
#include <optional>
#include <string>

std::optional<std::string> path_of(int index)
{
  std::optional<std::string> path;
  std::string texture_path = "textures[\"wood\"]";

#define GETPATH \
  { \
    if (index != -1) { \
      path = fmt::format("{}.elements[{}]", texture_path, index); \
    } \
  } \
  (void)0

  GETPATH;
  return path;
}

int main()
{
  int failures = 0;
  if (path_of(3).value_or("") != "textures[\"wood\"].elements[3]") ++failures;
  if (path_of(-1).has_value()) ++failures;
  return failures;
}
