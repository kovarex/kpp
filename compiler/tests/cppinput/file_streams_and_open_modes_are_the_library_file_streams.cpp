// cppinput: C++'s file streams of <fstream> are the library's (docs/stdlib/streams.md): ofstream OutFileStream,
// ifstream InFileStream and fstream FileStream, opened by a name at their construction or by open() in a mode of
// std::ios (out, in, binary, app, trunc, ate), read and written with << and >>, read(), write(), getline, seekg and
// tellg. As OpenEXR's ImfStdIO.cpp opens its files (`new std::ifstream(fileName, std::ios_base::binary)`), Blender's
// fileops.cc a std::fstream (`stream.open(path, mode)`) and OpenColorIO reads its LUT files a line at a time.
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>

int main()
{
	const char* name = "file_streams_and_open_modes.tmp";
	int failures = 0;
	{
		std::ofstream out(name, std::ios::out | std::ios::trunc | std::ios::binary);
		if (!out.is_open()) return 100;
		out << "first " << 12 << '\n';
		const char bytes[] = {'x', 'y'};
		out.write(bytes, 2);
	}
	{
		std::ofstream out;
		out.open(name, std::ios_base::app);
		out << "\nlast\n";
		out.close();
	}
	{
		std::ifstream in(name, std::ios_base::binary | std::ios_base::in);
		std::string word;
		int number = 0;
		in >> word >> number;
		if (word != "first" || number != 12) ++failures;
		in.ignore(1);
		char bytes[2] = {0, 0};
		in.read(bytes, 2);
		if (in.gcount() != 2 || bytes[0] != 'x' || bytes[1] != 'y') ++failures;
		std::string line;
		std::getline(in, line);
		std::getline(in, line);
		if (line != "last") ++failures;
		if (std::getline(in, line) || !in.eof()) ++failures;
	}
	{
		std::fstream stream;
		stream.open(name, std::ios::in | std::ios::out | std::ios::binary);
		if (!stream) return 101;
		stream.seekg(0, std::ios::end);
		std::streampos size = stream.tellg();
		if (size != std::streampos(17)) ++failures;
		stream.seekp(0, std::ios::beg);
		stream << "FIRST";
		stream.seekg(0);
		std::string word;
		stream >> word;
		if (word != "FIRST") ++failures;
	}
	{
		std::ifstream missing("no_such_file_streams_and_open_modes.tmp");
		if (missing.is_open() || missing.good()) ++failures;
	}
	remove(name);
	return failures;
}
