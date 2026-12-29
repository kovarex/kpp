// cppinput: a using-directive of a namespace of the library at a header's file scope is the header's and its readers', as one of a
// namespace of the program is, and one at a source file's file scope is the file's and that of the files that it includes after it.
// other.cpp reads none of them: its directory_entry is its own. Until 2026-12-29 such a directive was every file's, and
// other.cpp's name was ambiguous.
#pragma once
#include <filesystem>
#include <string>
using namespace std::filesystem;

inline std::string Leaf(const path& p)
{
  return p.filename().string();
}
