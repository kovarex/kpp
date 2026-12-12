// cppinput: a field's fill of one code point of several bytes (Blender's wm_xr_location_scouting.cc, a figure space,
// `{:\xe2\x80\x87>3}`) is one column of the field's width, as {fmt} counts it: std::alignRightColumns(x, 3,
// "\xe2\x80\x87"), whose fill is that text; a fill of one byte written as an escape is a char (`{:\x2a>4}`, '*';
// `{:\\<3}`, '\\'). Before, the calls stayed as they were, "'fmt' is not declared".
#include <string>

std::string label(int focal, float distance, int index, int width)
{
  return fmt::format("{:\xe2\x80\x87>3}mm d: {:\xe2\x80\x87<4.1f} {:\xe2\x80\x87>{}}", focal, distance, index, width);
}

int main()
{
  int failures = 0;
  std::string space = "\xe2\x80\x87";
  if (label(50, 2.5f, 3, 2) != space + "50mm d: 2.5" + space + " " + space + "3") ++failures;
  if (fmt::format("{:\x2a>4}|{:\\<3}", 7, 'x') != "***7|x\\\\") ++failures;
  return failures;
}
