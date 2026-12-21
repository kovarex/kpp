// SPDX-FileCopyrightText: 2025 Contributors to TPDE <https://tpde.org>
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
#pragma once

// kpp: an assembler writing PE/COFF objects (Windows', x86-64), as AssemblerElf
// writes ELF's, laid out as LLVM 19's objects for x86_64-pc-windows-msvc and
// x86_64-w64-windows-gnu are: one section of its own per function or global
// that asks for one (a COMDAT), the big object's header where the sections need
// it, relocations whose addend is written in place.

#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "tpde/Assembler.hpp"
#include "tpde/COFF.hpp"
#include "tpde/base.hpp"
#include "tpde/util/SmallVector.hpp"

namespace tpde::coff {

class AssemblerCoff : public Assembler {
protected:
  struct TargetInfoCoff : Assembler::TargetInfo {
    /// The machine of the file header.
    u16 machine;
  };

public:
  /// A SectionFlags::type that is not written to the object: .eh_frame and the
  /// LSDA's, which COFF's unwinding does not read.
  static constexpr u32 SECTION_NOT_WRITTEN = 1;

  /// Base names of the sections of each kind (SectionFlags::name is an offset
  /// in this, as the names a section gets are offsets of section_names).
  static constexpr std::string_view BASE_NAMES{".text\0.rdata\0.data\0.bss\0.tls$\0", 31};
  static constexpr u32 NAME_TEXT = 0, NAME_RDATA = 6, NAME_DATA = 13,
                       NAME_BSS = 19, NAME_TLS = 24;

  /// windows-gnu (MinGW-w64): a function's or global's own section has its
  /// name after a `$` (`.text$name`), as GCC's for ld.bfd and LLVM's for that
  /// target; the constructor list is `.ctors`, which MinGW's runtime runs from
  /// its end. Otherwise MSVC's: `.text` and `.CRT$XCU`.
  bool mingw = false;

  /// The header's time stamp is the time the object was written, which
  /// link.exe's /INCREMENTAL reads, as in LLVM's objects with
  /// -mincremental-linker-compatible (kpp's for MSVC); otherwise 0.
  bool time_stamp = false;

private:
  struct Sym {
    u32 name;      ///< Offset in names.
    u32 name_size; ///< Its length.
    u32 value = 0;
    u32 section = 0; ///< A SecRef's id, 0 while undefined.
    SymBinding binding;
    bool function = false;
  };

  /// Symbols by SymRef id (0: none). A section's symbol is not here: its
  /// SymRef is SECTION_SYMBOL | the section's id.
  std::vector<Sym> symbols;
  static constexpr u32 SECTION_SYMBOL = 0x8000'0000;

  /// What a section has beside its DataSection, by SecRef id.
  struct SectionExtra {
    /// The symbol that leads its COMDAT (defined in it), or, for an
    /// associative one, the symbol defined in the section it is linked with.
    SymRef comdat_sym;
    /// IMAGE_COMDAT_SELECT_*, 0: not a COMDAT.
    u8 selection = 0;
    /// A COMDAT that no symbol leads (MinGW's `.pdata$name`, `.xdata$name`).
    bool leaderless = false;
    /// A text section's unwind data: where its functions' RUNTIME_FUNCTIONs
    /// and UNWIND_INFOs go (add_unwind_info).
    SecRef pdata, xdata;
  };
  util::SmallVector<SectionExtra, 16> section_extras;

  /// MinGW's unwind data sections by their names (`.pdata$name`): the text
  /// sections of one comdat share them.
  std::unordered_map<std::string, std::pair<SecRef, SecRef>> mingw_unwind_sections;

  /// Symbol names, and section names (BASE_NAMES first), each ending in 0.
  std::string names, section_names;

public:
  explicit AssemblerCoff(const TargetInfoCoff &target_info)
      : Assembler(target_info) {
    init();
  }

  void reset() override;

private:
  void init();

  SectionExtra &extra(SecRef ref) {
    if (section_extras.size() <= ref.id()) {
      section_extras.resize(ref.id() + 1);
    }
    return section_extras[ref.id()];
  }

  u32 add_section_name(std::string_view base, std::string_view suffix);

public:
  /// \name Sections
  /// @{

  void rename_section(SecRef, std::string_view name) override;

  /// Names a function's or global's own section of the kind it was made of
  /// after it, for MinGW: `.text$name`.
  void name_section_after(SecRef, std::string_view name);

  std::string_view sec_name(SecRef ref) const {
    return std::string_view(section_names.data() + get_section(ref).name);
  }

  SymRef section_symbol(SecRef ref) override {
    return SymRef(SECTION_SYMBOL | ref.id());
  }

  /// Makes the section a COMDAT of the selection (not ASSOCIATIVE) led by sym,
  /// which is to be defined in it.
  void make_comdat(SecRef, SymRef sym, u8 selection);

  /// Makes the section an associative COMDAT, linked where the section sym is
  /// defined in (a COMDAT of this object) is.
  void make_associative(SecRef, SymRef sym);

  /// kpp: the symbol that leads the COMDAT a section is, or that an
  /// associative section's is linked with: what a section that goes with it
  /// is made associative to (LLVM's getCOMDATSymbol); invalid where the
  /// section is no COMDAT or one no symbol leads.
  SymRef comdat_key(SecRef ref) {
    const SectionExtra &e = extra(ref);
    return e.selection != 0 && !e.leaderless ? e.comdat_sym : SymRef();
  }

  /// The section of a constructor (init) or destructor list's entries of a
  /// priority, as LLVM 19 names it (getCOFFStaticStructorSection): MSVC's
  /// `.CRT$XCU` (`.CRT$XCA00100`, `.CRT$XCT01000`, `.CRT$XTX`, ...), MinGW's
  /// `.ctors` (`.ctors.65435`); associative to key's section where key is
  /// valid (the entry's COMDAT).
  SecRef create_structor_section(bool init, u32 priority, SymRef key = {});

  /// Windows x64's unwind data of a function in text from begin to end: its
  /// UNWIND_INFO in `.xdata` and its RUNTIME_FUNCTION in `.pdata`, each
  /// relocated by IMAGE_REL_AMD64_ADDR32NB, in the sections LLVM 19 puts them
  /// in (getWinCFISection): the text section's own where it is not `.text`,
  /// associative to its COMDAT where it is one, but MinGW's, which are COMDATs
  /// of no leader named after it (`.pdata$name` of `.text$name`).
  void add_unwind_info(SecRef text, u32 begin, u32 end, std::span<const u8> unwind_info) {
    add_unwind_info(text, begin, end, unwind_info, SymRef(), {}, {});
  }

  /// A field of a language-specific handler's data that holds an address:
  /// its offset in the data, relocated by IMAGE_REL_AMD64_ADDR32NB to sym
  /// plus addend (a section's symbol plus an offset in it, or a function's).
  struct HandlerDataReloc {
    u32 off;
    SymRef sym;
    i32 addend;
  };

  /// The same, of a function with an exception handler: after its
  /// UNWIND_INFO (whose flags say so), the handler's address (ADDR32NB to
  /// handler, an undefined symbol such as `__C_specific_handler`) and its
  /// language-specific data, whose address fields relocs relocate.
  void add_unwind_info(SecRef text,
                       u32 begin,
                       u32 end,
                       std::span<const u8> unwind_info,
                       SymRef handler,
                       std::span<const u8> handler_data,
                       std::span<const HandlerDataReloc> relocs);

  /// @}

  /// \name Symbols
  /// @{

private:
  [[nodiscard]] SymRef sym_add(std::string_view name, SymBinding binding, bool function);

public:
  /// An undefined symbol; a weak one is a weak external (extern_weak), which
  /// is 0 where the link defines none.
  [[nodiscard]] SymRef sym_add_undef(std::string_view name, SymBinding binding) override {
    return sym_add(name, binding, false);
  }

  [[nodiscard]] SymRef sym_predef_func(std::string_view name, SymBinding binding) override {
    return sym_add(name, binding, true);
  }

  [[nodiscard]] SymRef sym_predef_data(std::string_view name, SymBinding binding) override {
    return sym_add(name, binding, false);
  }

  [[nodiscard]] SymRef sym_predef_tls(std::string_view name, SymBinding binding) override {
    return sym_add(name, binding, false);
  }

  void sym_def(SymRef ref, SecRef sec, u64 pos, u64 size) override;

  /// Defines dst where src is defined (an alias), offset bytes
  /// after it (kpp).
  void sym_copy(SymRef dst, SymRef src, i64 offset = 0);

  std::string_view sym_name(SymRef ref) const {
    const Sym &sym = symbols[ref.id()];
    return std::string_view(names.data() + sym.name, sym.name_size);
  }

  /// The section a symbol is defined in (invalid while it is undefined).
  SecRef sym_section(SymRef ref) const {
    if (ref.id() & SECTION_SYMBOL) {
      return SecRef(ref.id() & ~SECTION_SYMBOL);
    }
    return SecRef(symbols[ref.id()].section);
  }

  /// @}

  std::vector<u8> build_object_file() override;
};

class AssemblerCoffX64 final : public AssemblerCoff {
  static const TargetInfoCoff TARGET_INFO;

public:
  /// x86-64's relocations, which CompilerX64 takes from its assembler
  /// (AssemblerElfX64's are ELF's): a 32-bit offset from the field's end (its
  /// addend as ELF's R_X86_64_PC32's: the field's address subtracted; this
  /// writes it in place as an offset from the field's end) and a call's.
  static constexpr u32 R_X64_PC32 = IMAGE_REL_AMD64_REL32;
  static constexpr u32 R_X64_CALL = IMAGE_REL_AMD64_REL32;

  explicit AssemblerCoffX64() : AssemblerCoff(TARGET_INFO) {}
};

} // namespace tpde::coff
