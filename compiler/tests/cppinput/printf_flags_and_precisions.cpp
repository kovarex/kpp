// cppinput: a printf format's ` ` and `#` flags, an integer's and a text's precision, `+` of an unsigned value, `%lc`:
// each the piece that writes C's text, which the case compares with snprintf's own (Unreal's log lines: `%#06x`,
// `% d`, `%.4d`, `%.3u`); such a call stayed ssprintf, which kpp has none of
#include <stddef.h>
#include <string>
extern "C" int snprintf(char* buffer, size_t size, const char* format, ...);
static int failures = 0;
template <class... Values> void same(const std::string& pieces, const char* format, Values... values)
{
  char buffer[128];
  snprintf(buffer, sizeof(buffer), format, values...);
  failures += pieces != buffer;
}
int main()
{
  for (int x : {0, 7, -7, 12345})
  {
    unsigned u = unsigned(x);
    long long wide = x;
    same(ssprintf("% d|% 5d|% 05d|%+ d|%-+6i|", x, x, x, x, x), "% d|% 5d|% 05d|%+ d|%-+6i|", x, x, x, x, x);
    same(ssprintf("%.4d|%8.3d|%-8.3d|%08.3d|%.0d|%+.2d", x, x, x, x, x, x), "%.4d|%8.3d|%-8.3d|%08.3d|%.0d|%+.2d", x, x, x, x, x, x);
    same(ssprintf("%.3u|% u|%+u|% lld|%.6lld", u, u, u, wide, wide), "%.3u|% u|%+u|% lld|%.6lld", u, u, u, wide, wide);
    same(ssprintf("%#x|%#06x|%#03x|%#X|%#o|%#10x|%#-10x|", u, u, u, u, u, u, u), "%#x|%#06x|%#03x|%#X|%#o|%#10x|%#-10x|", u, u, u, u, u, u, u);
    same(ssprintf("%.4x|%#.4X|%8.4x|%08.4x|%.0x|%.3o", u, u, u, u, u, u), "%.4x|%#.4X|%8.4x|%08.4x|%.0x|%.3o", u, u, u, u, u, u);
    same(ssprintf("% f|% .1f|% g|% 010.2f", x * 1.5, x * 1.5, x * 1.5, x * 1.5), "% f|% .1f|% g|% 010.2f", x * 1.5, x * 1.5, x * 1.5, x * 1.5);
  }
  const char* name = "abcdef";
  same(ssprintf("%.3s|%5.2s|%-5.2s|% s|%.9s", name, name, name, name, name), "%.3s|%5.2s|%-5.2s|% s|%.9s", name, name, name, name, name);
  std::string text = "abcdef";
  same(ssprintf("%.3s|%s", text.c_str(), text.c_str()), "%.3s|%s", text.c_str(), text.c_str());
  same(ssprintf("%lc%lc|%c", L'a', wchar_t('b'), 'c'), "%lc%lc|%c", L'a', wchar_t('b'), 'c');
  if (ssprintf("%lc|%4lc", u'\u20ac', u'x') != "\u20ac|   x")
    ++failures;
  return failures;
}
