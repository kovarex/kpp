// cppinput: a string macro the build defines (a -D flag, OpenTTD's `-DPERSONAL_DIR=".openttd"`, which reaches the
// converter in --convert-predefines' file: predefined_string_macro_written_out.predefines here) is written out at its
// uses, as a header's string macro is: no file defines it, so no file could declare it. A std::string's += of an
// expression that starts with one keeps its parentheses (OpenTTD's fileio.cpp).
#include <string>

int main()
{
  std::string home = std::string("/home/") + PERSONAL_DIR;
  std::string config = "/config/";
  config += PERSONAL_DIR[0] == '.' ? &PERSONAL_DIR[1] : PERSONAL_DIR;
  std::string shown = "in " PERSONAL_DIR;
  return home == "/home/.openttd" && config == "/config/openttd" && shown == "in .openttd" && sizeof(PERSONAL_DIR) == 9 ? 0 : 1;
}
