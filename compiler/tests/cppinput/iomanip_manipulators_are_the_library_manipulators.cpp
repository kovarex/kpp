// cppinput: the manipulators of <ios>, <istream>, <ostream> and <iomanip> are the library's of the same names
// (docs/stdlib/streams.md): setw, setprecision, setfill, setbase, setiosflags, resetiosflags, hex, dec, oct, fixed,
// scientific, hexfloat, defaultfloat, the bool ones (boolalpha, showbase, showpos, showpoint, uppercase, skipws,
// unitbuf and their no forms), left, right, internal, ws, ends, flush and endl, std:: as C++ wrote them, and written
// std:: where a `using namespace std;` or a `using std::setw;` (which goes) finds them. As Imath's ImathMatrix.h
// prints a matrix (`s << std::setw(width) << m[i][j]` after `std::ios_base::fmtflags oldFlags = s.flags();`), ceres
// prints its summaries (`std::setprecision(...)`, `std::fixed`, `std::setfill('0')`) and abseil its numbers (`std::hex`,
// `std::showbase`).
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>

using std::setw;

static std::string padded(int value)
{
	std::ostringstream s;
	s << setw(4) << value << '|' << std::setw(4) << std::left << value << '|' << std::right << std::setfill('0') << std::setw(4) << value;
	return s.str();
}

namespace numbers {
using namespace std;

static string floats(double value)
{
	ostringstream s;
	s << fixed << setprecision(2) << value << ' ' << scientific << value << ' ' << defaultfloat << value << ' ' << hexfloat << 1.0;
	return s.str();
}

static string integers(int value)
{
	stringstream s;
	s << hex << showbase << value << ' ' << uppercase << value << ' ' << nouppercase << noshowbase << oct << value << ' ' << dec;
	s << showpos << value << noshowpos << ' ' << setbase(16) << value << ' ' << setiosflags(ios::showbase) << value << resetiosflags(ios::showbase);
	s << ' ' << setbase(10) << internal << setw(5) << -value;
	return s.str();
}
}

int main()
{
	int failures = 0;
	if (padded(7) != "   7|7   |0007") ++failures;
	if (numbers::floats(0.5) != "0.50 5.00e-01 0.5 0x1p+0") ++failures;
	if (numbers::integers(26) != "0x1a 0X1A 32 +26 1a 0x1a -  26") ++failures;

	std::ostringstream b;
	b << std::boolalpha << true << ' ' << std::noboolalpha << true << std::showpoint << ' ' << 2.0 << std::noshowpoint << ' ' << 2.0;
	b << std::unitbuf << std::nounitbuf << std::ends << std::flush << std::endl;
	if (b.str() != std::string("true 1 2.00000 2", 16) + std::string(1, '\0') + "\n") ++failures;

	std::istringstream in(std::string("  a b\n  c"));
	char c1 = 0, c2 = 0, c3 = 0;
	in >> std::noskipws >> c1 >> std::skipws >> c2 >> std::ws >> c3;
	std::string rest;
	in >> std::ws >> rest;
	if (c1 != ' ' || c2 != 'a' || c3 != 'b' || rest != "c") ++failures;
	return failures;
}
