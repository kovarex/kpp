#pragma once
// A link in place: the objects of edited files written over their earlier versions in the executable the linker made of
// them, in some milliseconds where a link of the whole program takes a fifth of a second.
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

// The places that functions left since the executable's last link in full, each with a jump to where its function is now: what
// named the function then goes on calling it there, and its address is that place for all of the program.
using ElfJumps = std::vector<std::pair<uint64_t, uint64_t>>; // (the place, the function's)

// exe: an x86-64 executable that ld.lld linked from placed objects (elfplaces.hpp) among others, or that this changed
// since. objects: the paths of placed objects made since, the only change of its inputs; others: those of kpp's that did not
// change. The executable becomes what a link gives but for where things are in it, and for the jumps: their code, data and
// unwind records written over the earlier ones', relocated by the addresses its symbol table has, their debug information, the
// addresses the dynamic linker relocates, the symbols' sizes and new symbols, the build id.
// False, with why, before anything is written, for a change that takes a link: a global that moved, a name that is gone and
// that another object may have, or that the executable does not have (a library's function used for the first time), an
// executable that runs or that has a second name.
bool linkElfInPlace(const std::string& exe, const std::vector<std::string>& objects, const std::vector<std::string>& others, ElfJumps& jumps, std::string& why);

// The links of an executable, one after the other: which files each took, beside the executable (EXE.link.state), so that the next one
// knows what changed since.
class ElfLinks
{
public:
  // program: ld.lld; response: the text of its response file, a quoted argument a line. Its files are looked at now, before the link
  // reads them.
  ElfLinks(const std::string& exe, const std::string& program, const std::string& response);
  // The executable made this link's: as it is where nothing changed since the last one, with its placed objects written in place where
  // they alone changed, else by full, which runs the linker (why: what takes a full link). The linker's exit code, 0 for a link in
  // place. With KPP_CHECK_LINK=1 a link in place is compared with a full one, and 1 where they differ.
  int link(const std::function<int()>& full, std::string& why);

private:
  std::string exe, program, response;
  std::string inputs; // a line each: the path, its size, its time; first the response file's hash

  bool inPlace(ElfJumps& jumps, std::string& why);
  void linked(const ElfJumps& jumps) const;
  bool check(const ElfJumps& jumps) const;
  std::string stamp(const std::string& path) const;
};
