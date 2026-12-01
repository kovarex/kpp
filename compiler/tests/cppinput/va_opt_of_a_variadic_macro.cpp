// OpenTTD's debug.h: `#define Debug(facility, severity, format_string, ...) do { if (...) DebugPrint(facility,
// severity, fmt::format(FMT_STRING(format_string) __VA_OPT__(,) __VA_ARGS__)); } while (false)`. C++20's
// __VA_OPT__(x) is x where the macro's `...` has arguments and nothing where it has none; the conversion left it in
// the expansion, `f(a __VA_OPT__(,) b)`: 941 errors in converted OpenTTD.
int total = 0;

void record(int value) { total += value; }
void record(int value, int more) { total += value * more; }
int sum(int a, int b) { return a + b; }

#define REPORT(level, value, ...) do { if ((level) > 0) record(value __VA_OPT__(,) __VA_ARGS__); } while (false)
#define SUM(...) (0 __VA_OPT__(+ sum(__VA_ARGS__)))

int main()
{
  REPORT(1, 2);
  REPORT(1, 3, 4);
  REPORT(0, 100);
  int none = SUM();
  int some = SUM(5, 6);
  return total == 14 && none == 0 && some == 11 ? 0 : 1;
}
