// cppinput: an argument whose macro expands to a list (Blender's UNPACK2(v), `((v)[0]), ((v)[1])`), passed on by a
// variadic macro to another one, is that many arguments of the other macro, as C's rescan reads it: Blender's
// `CLOG_DEBUG(LOG, "tilt (x=%.4f, y=%.4f)", UNPACK2(tilt_unit))` gives CLOG_AT_LEVEL two arguments for it (until
// 2026-12-07 the converter split the mark of the argument it passed on at the list's comma, and wrote its first part
// again and again: all the memory there was)
#define UNPACK2(a) ((a)[0]), ((a)[1])
#define REPORT_AT(level, ...) report(level, __VA_ARGS__)
#define REPORT_POINT(...) REPORT_AT(2, __VA_ARGS__)

int total = 0;

void report(int level, const char *label, float x, float y)
{
  total = level + int(x) + int(y) + (label[0] == 'p' ? 1 : 0);
}

int main()
{
  float point[2] = {3.0f, 4.0f};
  REPORT_POINT("point", UNPACK2(point));
  return total == 10 ? 0 : 1;
}
