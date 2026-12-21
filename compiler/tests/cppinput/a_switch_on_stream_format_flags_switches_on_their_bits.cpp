// cppinput: a switch whose labels are a stream's format flags (abseil's int128.cc, `switch (flags & std::ios::basefield)
// { case std::ios::hex: ... case std::ios::oct: ... default: ... }`) switches on their bits, the integers C++ compares:
// kpp switches on no flags type.
#include <ios>
#include <sstream>
int Base(std::ios_base::fmtflags flags) {
  int base;
  switch (flags & std::ios::basefield) {
    case std::ios::hex:
      base = 16;
      break;
    case std::ios::oct:
      base = 8;
      break;
    default:  // std::ios::dec
      base = 10;
      break;
  }
  return base;
}
int main() {
  std::ostringstream os;
  os << std::hex;
  int failures = 0;
  if (Base(os.flags()) != 16) ++failures;
  if (Base(std::ios::oct | std::ios::showbase) != 8) ++failures;
  if (Base(std::ios::dec) != 10) ++failures;
  if (Base(std::ios::fmtflags()) != 10) ++failures;
  return failures;
}
