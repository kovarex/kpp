// cppinput: C++'s stream types of <ios>, <istream>, <ostream> and <fstream> are the library's (docs/stdlib/streams.md):
// ios, ios_base and basic_ios<char> are Ios, iostream IoStream, fstream FileStream, streamoff StreamOff and streampos
// StreamPos, a stream class template of char's (`basic_ostream<char, char_traits<char>>`) the library's stream, and
// the type members C++ reaches through ios and ios_base (fmtflags, iostate, openmode, seekdir, off_type, pos_type) are
// Ios's of the same names. (A string stream reaches its Ios through an ostream here: an IoStream has two Ios bases, so
// it converts to no Ios&, docs/stdlib/streams.md.) As OpenEXR's ImfStdIO.cpp keeps a stream's state (`std::ios_base::iostate`),
// its streams' places (`std::streamoff`, `std::streampos`) and reads and writes one stream (`std::iostream`), and
// as yaml-cpp and OpenColorIO save a stream's formatting (`std::ios_base::fmtflags flags = os.flags();`).
#include <fstream>
#include <ios>
#include <iostream>
#include <sstream>
#include <string>

static void restoreFormat(std::ios& stream, std::ios_base::fmtflags flags, std::streamsize precision)
{
	stream.flags(flags);
	stream.precision(precision);
}

static bool good(const std::basic_ios<char>& stream)
{
	return stream.good();
}

static void writeTo(std::basic_ostream<char, std::char_traits<char> >& out, int value)
{
	out << value;
}

static std::streamoff skip(std::istream& in, std::streamoff count)
{
	std::streampos before = in.tellg();
	in.seekg(count, std::ios_base::cur);
	return std::streamoff(in.tellg() - before);
}

static void writeTwice(std::iostream& stream, const std::string& text)
{
	stream << text << text;
}

int main()
{
	int failures = 0;
	std::stringstream s;
	std::ostream& os = s;
	std::ios_base::fmtflags flags = s.flags();
	std::streamsize precision = s.precision();
	s.setf(std::ios::fixed, std::ios::floatfield);
	s.precision(2);
	s << 1.5;
	restoreFormat(os, flags, precision);
	s << ' ' << 1.5;
	if (s.str() != "1.50 1.5") ++failures;

	std::ios::iostate state = s.rdstate();
	std::ios_base::openmode mode = std::ios_base::in | std::ios_base::out;
	std::ios::seekdir direction = std::ios::beg;
	std::ios::off_type offset = 0;
	std::ios::pos_type position = 0;
	if (state != std::ios::goodbit || !good(os) || mode != (std::ios::in | std::ios::out) || direction != std::ios_base::beg || offset != 0 || position != 0)
		++failures;

	std::stringstream in(std::string("abcdef"));
	if (skip(in, 3) != 3 || in.get() != 'd') ++failures;

	std::stringstream both;
	writeTwice(both, "ab");
	writeTo(both, 7);
	if (both.str() != "abab7") ++failures;
	return failures;
}
