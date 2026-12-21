// cppinput: C++'s istringstream is an istream only and its ostringstream an ostream only, so they are the library's
// InStringStream and OutStringStream (basic_istringstream<char> and basic_ostringstream<char> too), not its
// StringStream, which is both: a function overloaded for an istream& and an ostream& takes each without ambiguity, as
// OpenEXR's ImfStdIO.cpp's checkError of its StdISStream's and StdOSStream's members does.
#include <sstream>
#include <string>

namespace
{
bool checkError(std::istream& is, std::streamsize expected = 0)
{
	if (!is)
		return is.gcount() >= expected;
	return true;
}

int checkError(std::ostream& os)
{
	return os ? 0 : 1;
}
}

class StdISStream
{
public:
	bool read(char c[], int n)
	{
		_is.read(c, n);
		return checkError(_is, n);
	}
	bool seekg(int pos)
	{
		_is.seekg(pos);
		return checkError(_is);
	}
	std::string str() const { return _is.str(); }
	void str(const std::string& s) { _is.str(s); }

private:
	std::istringstream _is;
};

class StdOSStream
{
public:
	int write(const char c[], int n)
	{
		_os.write(c, n);
		return checkError(_os);
	}
	std::string str() const { return _os.str(); }

private:
	std::ostringstream _os;
};

int main()
{
	int failures = 0;
	StdOSStream out;
	failures += out.write("abcd", 4);
	StdISStream in;
	in.str(out.str());
	char buffer[4];
	if (!in.read(buffer, 2) || buffer[1] != 'b') ++failures;
	if (!in.seekg(1)) ++failures;
	if (in.read(buffer, 4)) ++failures;
	std::basic_istringstream<char> typed("5");
	std::basic_ostringstream<char, std::char_traits<char>> written;
	int five = 0;
	typed >> five;
	written << five;
	if (written.str() != "5" || checkError(written) != 0) ++failures;
	return failures;
}
