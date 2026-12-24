// SPDX-FileCopyrightText: 2025 Contributors to TPDE <https://tpde.org>
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
#pragma once

// kpp: the parts of the PE/COFF object format AssemblerCoff writes (Microsoft's
// "PE Format" specification), x86-64's alone.

#include "base.hpp"

namespace tpde::coff {

/// \name File headers
/// @{

enum : u16 {
  IMAGE_FILE_MACHINE_UNKNOWN = 0,
  IMAGE_FILE_MACHINE_AMD64 = 0x8664,
};

struct FileHeader {
  u16 Machine;
  u16 NumberOfSections;
  u32 TimeDateStamp;
  u32 PointerToSymbolTable;
  u32 NumberOfSymbols;
  u16 SizeOfOptionalHeader;
  u16 Characteristics;
};
static_assert(sizeof(FileHeader) == 20);

/// The big object's header (MSVC's /bigobj): up to 2^31 sections, 32-bit
/// section numbers in its symbols.
struct BigObjHeader {
  u16 Sig1; ///< IMAGE_FILE_MACHINE_UNKNOWN
  u16 Sig2; ///< 0xFFFF
  u16 Version;
  u16 Machine;
  u32 TimeDateStamp;
  u8 UUID[16];
  u32 unused1;
  u32 unused2;
  u32 unused3;
  u32 unused4;
  u32 NumberOfSections;
  u32 PointerToSymbolTable;
  u32 NumberOfSymbols;
};
static_assert(sizeof(BigObjHeader) == 56);

constexpr u8 BIGOBJ_MAGIC[16] = {0xc7, 0xa1, 0xba, 0xd1, 0xee, 0xba, 0xa9, 0x4b,
                                 0xaf, 0x20, 0xfa, 0xf6, 0x6a, 0xa4, 0xdc, 0xb8};

/// The most sections the plain header's 16-bit section numbers name (above
/// them are the reserved numbers); an object with more has the big header.
constexpr u32 MAX_SECTIONS_16 = 65279;

/// @}

/// \name Sections
/// @{

struct SectionHeader {
  char Name[8];
  u32 VirtualSize;
  u32 VirtualAddress;
  u32 SizeOfRawData;
  u32 PointerToRawData;
  u32 PointerToRelocations;
  u32 PointerToLinenumbers;
  u16 NumberOfRelocations;
  u16 NumberOfLinenumbers;
  u32 Characteristics;
};
static_assert(sizeof(SectionHeader) == 40);

enum : u32 {
  IMAGE_SCN_CNT_CODE = 0x00000020,
  IMAGE_SCN_CNT_INITIALIZED_DATA = 0x00000040,
  IMAGE_SCN_CNT_UNINITIALIZED_DATA = 0x00000080,
  IMAGE_SCN_LNK_INFO = 0x00000200,
  IMAGE_SCN_LNK_REMOVE = 0x00000800,
  IMAGE_SCN_LNK_COMDAT = 0x00001000,
  /// The alignment: IMAGE_SCN_ALIGN_1BYTES * (log2(align) + 1), up to 8192.
  IMAGE_SCN_ALIGN_1BYTES = 0x00100000,
  IMAGE_SCN_ALIGN_MASK = 0x00F00000,
  IMAGE_SCN_LNK_NRELOC_OVFL = 0x01000000,
  IMAGE_SCN_MEM_DISCARDABLE = 0x02000000,
  IMAGE_SCN_MEM_EXECUTE = 0x20000000,
  IMAGE_SCN_MEM_READ = 0x40000000,
  IMAGE_SCN_MEM_WRITE = 0x80000000,
};

/// The largest alignment a section's characteristics can say.
constexpr u32 MAX_SECTION_ALIGN = 8192;

/// A COMDAT section's selection (its section definition's).
enum : u8 {
  IMAGE_COMDAT_SELECT_NODUPLICATES = 1,
  IMAGE_COMDAT_SELECT_ANY = 2,
  IMAGE_COMDAT_SELECT_SAME_SIZE = 3,
  IMAGE_COMDAT_SELECT_EXACT_MATCH = 4,
  IMAGE_COMDAT_SELECT_ASSOCIATIVE = 5,
  IMAGE_COMDAT_SELECT_LARGEST = 6,
};

/// @}

/// \name Symbols
/// @{

// (Their records and relocations are packed: 18, 20 and 10 bytes.)
#pragma pack(push, 1)

/// A symbol of the plain header's object.
struct Symbol16 {
  u8 Name[8];
  u32 Value;
  i16 SectionNumber;
  u16 Type;
  u8 StorageClass;
  u8 NumberOfAuxSymbols;
};
static_assert(sizeof(Symbol16) == 18);

/// A symbol of the big object's.
struct Symbol32 {
  u8 Name[8];
  u32 Value;
  i32 SectionNumber;
  u16 Type;
  u8 StorageClass;
  u8 NumberOfAuxSymbols;
};
static_assert(sizeof(Symbol32) == 20);

/// A section symbol's auxiliary record (as long as a symbol: 18 or 20 bytes).
struct AuxSectionDefinition {
  u32 Length;
  u16 NumberOfRelocations;
  u16 NumberOfLinenumbers;
  u32 CheckSum;
  u16 Number;
  u8 Selection;
  u8 unused;
  u16 NumberHighPart; ///< (the big object's: the high half of Number)
};
static_assert(sizeof(AuxSectionDefinition) == 18);

/// A weak external's auxiliary record.
struct AuxWeakExternal {
  u32 TagIndex;
  u32 Characteristics;
};

enum : i32 {
  IMAGE_SYM_UNDEFINED = 0,
  IMAGE_SYM_ABSOLUTE = -1,
  IMAGE_SYM_DEBUG = -2,
};

enum : u16 {
  IMAGE_SYM_DTYPE_FUNCTION = 0x20, ///< (its complex type, shifted by 4)
};

enum : u8 {
  IMAGE_SYM_CLASS_EXTERNAL = 2,
  IMAGE_SYM_CLASS_STATIC = 3,
  IMAGE_SYM_CLASS_WEAK_EXTERNAL = 105,
};

enum : u32 {
  IMAGE_WEAK_EXTERN_SEARCH_NOLIBRARY = 1,
  IMAGE_WEAK_EXTERN_SEARCH_LIBRARY = 2,
  IMAGE_WEAK_EXTERN_SEARCH_ALIAS = 3,
};

/// @}

/// \name Relocations
/// @{

struct Relocation {
  u32 VirtualAddress;
  u32 SymbolTableIndex;
  u16 Type;
};
static_assert(sizeof(Relocation) == 10);
#pragma pack(pop)

enum : u16 {
  IMAGE_REL_AMD64_ABSOLUTE = 0x0000,
  IMAGE_REL_AMD64_ADDR64 = 0x0001,
  IMAGE_REL_AMD64_ADDR32 = 0x0002,
  IMAGE_REL_AMD64_ADDR32NB = 0x0003,
  IMAGE_REL_AMD64_REL32 = 0x0004,
  IMAGE_REL_AMD64_REL32_1 = 0x0005,
  IMAGE_REL_AMD64_REL32_2 = 0x0006,
  IMAGE_REL_AMD64_REL32_3 = 0x0007,
  IMAGE_REL_AMD64_REL32_4 = 0x0008,
  IMAGE_REL_AMD64_REL32_5 = 0x0009,
  IMAGE_REL_AMD64_SECTION = 0x000A,
  IMAGE_REL_AMD64_SECREL = 0x000B,
};

/// @}

/// \name x64's unwind data (Microsoft's "x64 exception handling")
/// @{

/// A function's entry in `.pdata`: its start, its end and its UNWIND_INFO in
/// `.xdata`, each an address relative to the image (IMAGE_REL_AMD64_ADDR32NB).
struct RuntimeFunction {
  u32 BeginAddress;
  u32 EndAddress;
  u32 UnwindInfoAddress;
};
static_assert(sizeof(RuntimeFunction) == 12);

/// UNWIND_INFO: a byte of version (1) and flags (UNW_FLAG_*, the high 5 bits),
/// the prologue's size, the count of unwind code slots, the frame register and
/// its offset from rsp in 16 bytes (the high 4 bits); then the codes, the last
/// step of the prologue first, as many slots as an even count takes; then a
/// handler and its data where the flags ask for one.
enum : u8 {
  UNWIND_INFO_VERSION = 1,
  UNW_FLAG_NHANDLER = 0,
  UNW_FLAG_EHANDLER = 1,
  UNW_FLAG_UHANDLER = 2,
  UNW_FLAG_CHAININFO = 4,
};

/// An unwind code slot (u16): the offset in the prologue where its step ends,
/// then the operation (low 4 bits) and its info (high 4 bits); some take the
/// next slots too.
enum : u8 {
  UWOP_PUSH_NONVOL = 0, ///< push of the register in the info
  UWOP_ALLOC_LARGE = 1, ///< info 0: next slot * 8 bytes, 1: the next two slots' bytes
  UWOP_ALLOC_SMALL = 2, ///< info * 8 + 8 bytes (8 to 128)
  UWOP_SET_FPREG = 3,   ///< the frame register set to rsp + its offset
  UWOP_SAVE_NONVOL = 4, ///< the register in the info stored at the next slot * 8
};

/// @}

} // namespace tpde::coff
