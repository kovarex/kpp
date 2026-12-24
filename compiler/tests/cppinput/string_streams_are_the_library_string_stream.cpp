// cppinput: C++'s stringstream, ostringstream and istringstream (<sstream>) are the library's StringStream,
// OutStringStream and InStringStream: `<<` writes text, a string_view and characters to it, str() is the text, and
// getline reads it a line or a field at a time. As OpenTTD builds its information texts (engine_gui.cpp's
// `std::stringstream res; res << GetString(...); res << '\n'; return res.str();`, cargotype.cpp's `line <<
// list_separator` of a string_view) and splits text (driver.cpp's `std::istringstream buffer(name);
// std::getline(buffer, dname, ':'); while (std::getline(buffer, param, ','))`, fileio.cpp's getline in a for's
// condition, console_cmds.cpp's lines).
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

static std::string Describe(std::string_view separator)
{
	std::stringstream res;
	res << std::string("cost");
	res << separator;
	res << "weight" << '\n';
	return res.str();
}

int main()
{
	int failures = 0;
	if (Describe(", ") != "cost, weight\n") ++failures;

	std::ostringstream out;
	out << "a" << 'b';
	if (out.str() != "ab") ++failures;

	std::string name = "null:a,b,,c";
	std::istringstream buffer(name);
	std::string dname;
	std::getline(buffer, dname, ':');
	std::string param;
	std::vector<std::string> parms;
	while (std::getline(buffer, param, ',')) parms.push_back(param);
	if (dname != "null" || parms.size() != 4 || parms[2] != "" || parms[3] != "c") ++failures;

	std::istringstream ss(std::string("a/../b/./c"));
	std::vector<std::string> tokens;
	for (std::string token; std::getline(ss, token, '/'); /* nothing */) {
		if (token == "..") {
			tokens.pop_back();
		} else if (token != ".") {
			tokens.push_back(token);
		}
	}
	if (tokens.size() != 2 || tokens[0] != "b" || tokens[1] != "c") ++failures;

	std::istringstream in(std::string("one\ntwo\n"));
	std::string line;
	int lines = 0;
	while (std::getline(in, line)) ++lines;
	if (lines != 2 || !in.eof()) ++failures;
	return failures;
}
