// cppinput: the constants C++ code reaches through std::ios and std::ios_base are the library Ios's of the same names
// (docs/stdlib/streams.md): the format flags (fixed, hex, left, ... and the groups floatfield, basefield, adjustfield),
// the state bits (goodbit, eofbit, failbit, badbit), the open modes (in, out, app, ate, trunc, binary), the seek
// directions (beg, cur, end), and ios::sync_with_stdio. As ceres's and abseil's code sets a stream's flags
// (`os.setf(std::ios::scientific, std::ios::floatfield)`, `std::ios_base::adjustfield`), OpenEXR checks a stream's
// state (`is.rdstate() & std::ios::failbit`) and opens its files (`std::ios_base::binary | std::ios_base::in`).
#include <iostream>
#include <sstream>
#include <string>

int main()
{
	std::ios::sync_with_stdio(false);
	int failures = 0;
	std::ostringstream os;
	os.setf(std::ios::scientific, std::ios::floatfield);
	os.precision(3);
	os << 1234.5;
	os.unsetf(std::ios_base::floatfield);
	os << ' ';
	os.setf(std::ios::hex, std::ios::basefield);
	os.setf(std::ios_base::showbase | std::ios_base::uppercase);
	os << 255;
	os.setf(std::ios::dec, std::ios_base::basefield);
	os.unsetf(std::ios::showbase | std::ios::uppercase);
	os << ' ';
	os.width(5);
	os.setf(std::ios::left, std::ios::adjustfield);
	os << 42;
	os << '|';
	os.width(5);
	os.setf(std::ios_base::internal, std::ios_base::adjustfield);
	os.setf(std::ios::showpos);
	os << 7;
	if (os.str() != "1.234e+03 0XFF 42   |+   7") ++failures;
	if ((os.flags() & std::ios::showpos) != std::ios::showpos) ++failures;

	std::istringstream is(std::string("12 x"));
	int value = 0;
	is >> value >> value;
	if (!(is.rdstate() & std::ios::failbit) || (is.rdstate() & std::ios_base::badbit)) ++failures;
	is.clear();
	if (is.rdstate() != std::ios::goodbit) ++failures;
	is.seekg(0, std::ios::end);
	is.seekg(-1, std::ios_base::cur);
	char c = 0;
	is.get(c);
	if (c != 'x') ++failures;
	is.get(c);
	if (!(is.rdstate() & std::ios::eofbit)) ++failures;
	is.clear();
	is.seekg(0, std::ios::beg);
	is >> value;
	if (value != 12) ++failures;

	std::stringstream app(std::string("ab"), std::ios::in | std::ios::out | std::ios::app);
	app << "c";
	std::stringstream ate(std::string("ab"), std::ios_base::out | std::ios_base::ate);
	ate << "c";
	if (app.str() != "abc" || ate.str() != "abc") ++failures;
	return failures;
}
