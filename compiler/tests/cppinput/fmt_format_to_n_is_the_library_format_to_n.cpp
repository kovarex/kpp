// cppinput: fmt::format_to_n(out, n, format, values...) is std::formatToN(out, n, pieces...), whose result's out and size
// are {fmt}'s: the iterator past the last character written and the whole text's size (Blender's path_templates.cc,
// which writes a number into a buffer of its own so).
#include <string>

#define FORMAT_BUFFER_SIZE 16

static int format_int_to_string(char r_output_string[FORMAT_BUFFER_SIZE], const long long integer_value, int digits)
{
  int output_length = fmt::format_to_n(r_output_string, FORMAT_BUFFER_SIZE - 1, "{:0{}}", integer_value, digits).size;
  r_output_string[output_length] = '\0';
  return output_length;
}

int main()
{
  int failures = 0;
  char buffer[FORMAT_BUFFER_SIZE];
  if (format_int_to_string(buffer, 42, 5) != 5 || std::string(buffer) != "00042")
    ++failures;
  char small[4] = {};
  auto result = fmt::format_to_n(small, 3, "{}-{}", 12, 34);
  if (result.size != 5 || result.out != small + 3 || std::string(small, 3) != "12-")
    ++failures;
  return failures;
}
