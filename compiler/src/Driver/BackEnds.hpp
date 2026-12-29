#pragma once
// A release build's ThinLTO link in the parts that kpp runs itself (BackEnds.cpp).
#include <string>
#include <vector>

namespace driver
{
// The link: what `kpp --thin-link FILE` reads from FILE.
struct ThinLink
{
  std::string clang;                // that links, and runs each module's back end
  std::string state;                // the folder that keeps the back ends' objects for the next link (EXE.backends)
  unsigned threads = 1;
  std::string indexOption;          // the linker's option that has it write what it decided for each module and link nothing
  std::string whole;                // the response file of the same link by lld alone
  std::string cache;                // the folder of that link's cache
  std::vector<std::string> backEnd; // a back end's arguments, but for its module's
  std::vector<std::string> modules; // the program's, in the link's order: bitcode
  std::string lines;                // the lines of the link's response file after the modules'

  std::string text() const;
  bool read(const std::string& text);
};

// `kpp --thin-link PATH`: its exit code, the link's.
int runThinLink(const std::string& path);
}
