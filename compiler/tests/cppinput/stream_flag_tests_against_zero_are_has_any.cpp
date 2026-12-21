// cppinput: a test of a stream's flags against 0, `(is.rdstate() & std::ios::failbit) == 0` and `!= 0`, is written as the
// set's own test, `!(is.rdstate()).hasAny(std::Ios::failbit)` and `(is.rdstate()).hasAny(std::Ios::failbit)`: kpp's stream
// flags (FormatFlags, IoState, OpenMode) are a `flags` type, which has no comparison with an integer. Through ios and
// ios_base, a bare ios after `using namespace std;`, and an expression of its own on the left. As OpenEXR checks a
// stream's state and abseil and ceres a stream's format flags. And `std::remove(path)` of <cstdio>, of one argument, is
// C's remove, not the algorithm's.
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

static bool failed(std::istream& is)
{
	return (is.rdstate() & std::ios::failbit) != 0;
}

namespace formats {
using namespace std;

static bool showsBase(const ostream& os)
{
	return (os.flags() & ios::showbase) != 0;
}
}

int main()
{
	int failures = 0;
	std::istringstream is(std::string("12 x"));
	int value = 0;
	is >> value;
	if ((is.rdstate() & std::ios::failbit) == 0 && !failed(is)) {} else ++failures;
	is >> value;
	if ((is.rdstate() & std::ios_base::failbit) == 0 || !failed(is)) ++failures;
	if (((is.rdstate() | std::ios::eofbit) & std::ios::badbit) != 0) ++failures;

	std::ostringstream os;
	if (formats::showsBase(os)) ++failures;
	os.setf(std::ios::showbase);
	if (!formats::showsBase(os)) ++failures;

	const char* name = "stream_flag_tests_against_zero.tmp";
	{
		std::ofstream out(name);
		out << "x";
	}
	if (std::remove(name) != 0) ++failures;
	return failures;
}
