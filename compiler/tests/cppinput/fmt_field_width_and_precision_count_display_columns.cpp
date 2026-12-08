// cppinput: {fmt} counts a field's width in display columns, a wide character two and an accented letter one, where
// printf counts bytes: a text's `{:>6}`, `{:<6}` and `{:6}` are std::alignRightColumns and std::alignLeftColumns, and a
// text's precision, which {fmt} 12 counts in columns, std::columns(text, n) (--convert-fmt-version 12, Blender's {fmt});
// a number's width stays std::alignRight, its text as many columns as bytes. Before, a text's width counted bytes, so
// "café" in `{:>6}` had one space where {fmt} wrote two, silently, and its precision code points.
#include <string>

int main()
{
  int failures = 0;
  std::string cafe = "café", japan = "日本";
  const char *name = "Suzanne";
  if (fmt::format("[{:>6}]", cafe) != "[  café]") ++failures;
  if (fmt::format("[{:<6}|{:6}|{:>{}}]", japan, japan, japan, 6) != "[日本  |日本  |  日本]") ++failures;
  if (fmt::format("[{:.3}|{:>5.3}|{:.4}]", "日本語", "日本語", japan) != "[日|   日|日本]") ++failures;
  if (fmt::format("{:>4}|{:>4}|{:>10.4}", 42, "é", name) != "  42|   é|      Suza") ++failures;
  return failures;
}
