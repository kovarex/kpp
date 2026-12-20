// cppinput: a using-declaration of a std name the converter has no kpp name for (`using std::quoted;`: kpp's std has no
// quoted) is removed, with a TODO in CONVERSION.md, at file scope, in a namespace and in a block; the name's uses, if any,
// are not declared where they are written. Until 2026-12-19 it was written `using setw;`, a using-declaration of
// nothing, which made setw count as declared in every file of the program: kpp's check passed another file's use of it
// (glog's logging.cc's `using std::setw;` hid Imath's 20 uses of setw, which failed at code generation). Its
// using-declaration of a std name kpp has (of string) goes as before, its uses written as the library's.
#include <iomanip>
#include <string>

using std::quoted;
using std::string;

namespace logging {
using std::put_time;

int width()
{
	using std::get_time;
	return 4;
}
}

int main()
{
	string s = "ab";
	return logging::width() == 4 && s.size() == 2 ? 0 : 1;
}
