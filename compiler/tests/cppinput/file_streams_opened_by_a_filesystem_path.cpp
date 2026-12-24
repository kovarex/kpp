// cppinput: C++'s ifstream, ofstream and fstream opened by a std::filesystem::path (C++17's constructors and open of
// one) are the library's file streams of a path, as OpenEXR's ImfStdIO.cpp opens its files:
// `new ifstream (filesystem::u8path (filename), ios_base::in | ios_base::binary)` and its ofstream twin.
#include <filesystem>
#include <fstream>
#include <string>

using namespace std;

namespace
{
inline ifstream*
make_ifstream (const char* filename)
{
    return new ifstream (filesystem::u8path (filename),
                         ios_base::in | ios_base::binary);
}

inline ofstream*
make_ofstream (const char* filename)
{
    return new ofstream (filesystem::u8path (filename),
                         ios_base::out | ios_base::binary);
}
}

int main()
{
    int failures = 0;
    const char* name = "file_streams_opened_by_a_filesystem_path.out";
    ofstream* out = make_ofstream (name);
    *out << "first\n";
    delete out;
    filesystem::path path (name);
    {
        ofstream more;
        more.open (path, ios_base::app);
        more << "second\n";
    }
    ifstream* in = make_ifstream (name);
    string line;
    getline (*in, line);
    if (line != "first") ++failures;
    delete in;
    {
        fstream both (path);
        getline (both, line);
        getline (both, line);
        if (line != "second") ++failures;
    }
    {
        ifstream again;
        again.open (path);
        if (!again.is_open ()) ++failures;
    }
    filesystem::remove (path);
    return failures;
}
