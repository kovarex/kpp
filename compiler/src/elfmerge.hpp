#pragma once
// Two ELF relocatable objects of one module made into one (backend.cpp, KPP_BACKEND=tpde): TPDE's object and LLVM's
// of the functions TPDE leaves to it. The driver then has one object per module, as with any other back end.
#include <string>
#include <string_view>
#include <unordered_set>

// The object holding the sections, symbols and relocations of first and second (64-bit little-endian relocatable
// objects of one machine), in merged; false with error set when either is not one, or when both define a global symbol
// outside a COMDAT group the two have alike.
// - A global symbol both name is one symbol: the definition, where one defines it.
// - localNames are the module's own names of local linkage: an undefined symbol of one object by such a name is the
//   other object's local symbol of that name (each half of the module defines what it compiled and names the rest).
// - A COMDAT group of the same signature in both is one group: its sections are both's, or, where both define the same
//   symbol in it (a group each back end writes for itself, as DW.ref.__gxx_personality_v0), the first's alone.
// - A DWARF section (.debug_*, outside groups) of the second joins the first's of the same name, its bytes after the
//   first's, as a link joins them: a DWARF reader of an object reads one section of each name.
// - .llvm_addrsig is left out (its symbol indices are the input's): the linker takes every symbol as address-significant.
bool mergeElfObjects(std::string_view first, std::string_view second, const std::unordered_set<std::string_view>& localNames,
                     std::string& merged, std::string& error);
