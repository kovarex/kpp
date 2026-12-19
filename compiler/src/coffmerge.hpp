#pragma once
// Two COFF objects of one module made into one (backend.cpp), as elfmerge.hpp makes two ELF objects one: on a Windows
// target, TPDE's object and LLVM's of the functions TPDE leaves to it, so that the driver has one object per module. A
// test splits a module's functions between two objects of LLVM's and merges them (KPP_TEST_SPLIT_COFF, backend.cpp).
#include <string>
#include <string_view>
#include <unordered_set>

// The object holding the sections, symbols and relocations of first and second (COFF relocatable objects of one machine,
// each in the plain or the big object form, /bigobj's), in merged: the plain form, or the big one where it has more than
// 65,279 sections. False with error set when either is not one, or holds what the merge does not handle (it drops
// nothing silently):
// - An external symbol both name is one symbol: the definition, where one defines it (a weak external, where neither
//   does), and an error where both define it.
// - localNames are the module's own names of local linkage: an undefined external symbol of one object by such a name is
//   the other object's static symbol of that name (each half of the module defines what it compiled and names the rest).
// - A COMDAT section whose leader (its external symbol) both have is one: the first's, with the sections associative to
//   it; the second's and the sections associative to it are left out. Their selections must be the same: any, or the
//   same size or contents where the selection says so (no duplicates is an error, as is largest of two sizes). MinGW's
//   COMDAT sections without a symbol (a function's .pdata$NAME and .xdata$NAME) are kept: both having one of a name is an
//   error.
// - The .drectve sections (the linker's directives, which a linker reads one of per object) are one, their texts in
//   order; one @feat.00 (the two must say the same, absent being 0); the first's .file symbols.
// - .llvm_addrsig is left out (its symbol indices are the input's): the linker takes every symbol as address-significant.
// - CodeView: one of the two may have it (.debug$S, and .debug$T's types, whose indices are the object's own), kept as it
//   is. Both is an error: an object's .debug$S sections share its string table and file checksums, and its types are one
//   stream, so merging two halves' would take their types merged into one .debug$T (as a linker merges objects' into a
//   PDB, type indices of the second rewritten in its symbol records), and their string tables and checksums made one.
// - Not handled (an error): COFF line numbers, symbols of other storage classes than external, static, label, weak
//   external and file (a function's .bf and .ef, a CLR token), common symbols both have, .llvm.call-graph-profile.
bool mergeCoffObjects(std::string_view first, std::string_view second, const std::unordered_set<std::string_view>& localNames,
                      std::string& merged, std::string& error);
