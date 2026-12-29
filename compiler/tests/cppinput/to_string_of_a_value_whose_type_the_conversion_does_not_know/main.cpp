// cppinput: std::to_string of a value whose type the conversion does not know calls toStringAsStd, which the conversion
// writes into the program (until 2026-12-29 only the overrides of a program had it, and any other's call named no
// function)
#include <string>
#include <vector>

enum Kind { First, Second };

template <typename T>
static std::string shown(T value)
{
  return std::to_string(value);
}
static auto half(int x) { return x / 2.0; }

int main()
{
  const std::vector<int> v = {1, 2, 3};
  if (std::to_string(v.size()) + "," + std::to_string(half(5)) + "," + std::to_string(v.size() > 2) != "3,2.500000,1")
    return 1;
  if (shown(5) != "5" || shown(-5L) != "-5" || shown(5000000000ull) != "5000000000" || shown((short)-300) != "-300")
    return 2;
  if (shown(0.1f) != "0.100000" || shown(2.5) != "2.500000" || shown(1.5L) != "1.500000")
    return 3;
  if (shown('A') != "65" || shown((unsigned char)65) != "65" || shown((signed char)-3) != "-3" || shown(true) != "1")
    return 4;
  return shown(Second) == "1" && shown(L'x') == "120" && shown(u'y') == "121" && shown(U'z') == "122" ? 0 : 5;
}
