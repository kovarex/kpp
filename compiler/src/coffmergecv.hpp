#pragma once
// The CodeView of the two COFF objects of one module made one, for coffmerge.cpp: TPDE's object (the first) and LLVM's of
// the functions TPDE leaves to it (the second) each describe their own functions, and an object has one type stream, one
// string table and one table of file checksums, which its .debug$S sections share. Built in a kpp with LLVM (it reads the
// records with LLVM's CodeView library); without it, coffmerge refuses CodeView in both objects.
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

struct CodeViewSection
{
  std::string_view data;
  bool comdat = false;               // (associative to a COMDAT function's or variable's section)
  std::vector<uint32_t> relocations; // its relocations' addresses, moved where its bytes move
  bool rewritten = false;            // bytes holds its data, which data no longer is
  std::string bytes;
};

struct CodeViewHalf
{
  std::vector<CodeViewSection> symbols; // its .debug$S sections, in order
  bool hasTypes = false;
  std::string_view types; // its .debug$T
};

// The two halves' CodeView made one object's: the first's type stream (.debug$T) is kept, the second's records appended to
// it (types merged: the first's .debug$T becomes it, and the second's is left out), every type index the second's records
// name raised by the first's record count (LLVM's TypeIndexDiscovery: a record of a kind it does not know is an error, never
// copied as it is). The second's file checksums go into the first's FILECHKSMS subsection, their names into its
// STRINGTABLE (where the first has none: added to its first .debug$S outside a COMDAT), and the second's LINES and
// INLINEELINES subsections and S_INLINESITE annotations name them at their new offsets. The second's S_OBJNAME,
// S_COMPILE* and S_BUILDINFO go (an object has one of each: the first's). Records both halves write alike stay twice: a
// linker makes equal type records one. A section whose bytes change is rewritten (rewritten, bytes) with its relocations'
// addresses moved; a relocation in bytes left out is an error. False with error set when either half holds what this does
// not handle (another subsection kind, a symbol record naming the string table, a malformed record).
bool mergeCodeView(CodeViewHalf& first, CodeViewHalf& second, std::string& types, std::string& error);
