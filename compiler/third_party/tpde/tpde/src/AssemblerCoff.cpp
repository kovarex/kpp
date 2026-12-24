// SPDX-FileCopyrightText: 2025 Contributors to TPDE <https://tpde.org>
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

// kpp: AssemblerCoff.hpp's writer of PE/COFF objects.

#include "tpde/AssemblerCoff.hpp"

#include <cstdio>
#include <cstring>
#include <ctime>

#include "tpde/COFF.hpp"
#include "tpde/util/misc.hpp"

namespace tpde::coff {

void AssemblerCoff::init() {
  symbols.resize(1); // (SymRef 0 is none)
  names.clear();
  section_names.assign(BASE_NAMES);
}

void AssemblerCoff::reset() {
  Assembler::reset();
  symbols.clear();
  section_extras.clear();
  mingw_unwind_sections.clear();
  init();
}

u32 AssemblerCoff::add_section_name(std::string_view base, std::string_view suffix) {
  u32 offset = section_names.size();
  section_names.append(base);
  section_names.append(suffix);
  section_names.push_back('\0');
  return offset;
}

void AssemblerCoff::rename_section(SecRef ref, std::string_view name) {
  get_section(ref).name = add_section_name(name, {});
}

void AssemblerCoff::name_section_after(SecRef ref, std::string_view name) {
  DataSection &sec = get_section(ref);
  std::string base(section_names.data() + sec.name); // (a copy: section_names grows)
  base += '$';
  sec.name = add_section_name(base, name);
}

void AssemblerCoff::make_comdat(SecRef ref, SymRef sym, u8 selection) {
  assert(selection != 0 && selection != IMAGE_COMDAT_SELECT_ASSOCIATIVE);
  get_section(ref).flags |= IMAGE_SCN_LNK_COMDAT;
  SectionExtra &e = extra(ref);
  e.comdat_sym = sym;
  e.selection = selection;
}

void AssemblerCoff::make_associative(SecRef ref, SymRef sym) {
  get_section(ref).flags |= IMAGE_SCN_LNK_COMDAT;
  SectionExtra &e = extra(ref);
  e.comdat_sym = sym;
  e.selection = IMAGE_COMDAT_SELECT_ASSOCIATIVE;
}

SecRef AssemblerCoff::create_structor_section(bool init, u32 priority, SymRef key) {
  std::string name;
  u32 flags = IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ;
  if (!mingw) {
    // (low priorities run first: the linker sorts the sections by name, and the
    // CRT's own are .CRT$XCA and .CRT$XCL; 200 and 400 are init_seg(compiler)
    // and init_seg(lib), C and L without a suffix)
    name = init ? ".CRT$XC" : ".CRT$XT";
    if (priority == 65535) {
      name += init ? "U" : "X";
    } else {
      name += priority < 200 ? 'A' : priority < 400 ? 'C' : priority == 400 ? 'L' : 'T';
      if (priority != 200 && priority != 400) {
        char digits[8];
        std::snprintf(digits, sizeof(digits), "%05u", priority);
        name += digits;
      }
    }
  } else {
    flags |= IMAGE_SCN_MEM_WRITE;
    name = init ? ".ctors" : ".dtors";
    if (priority != 65535) {
      char digits[8];
      std::snprintf(digits, sizeof(digits), ".%05u", 65535 - priority);
      name += digits;
    }
  }
  TargetInfo::SectionFlags section_flags{.type = 0, .flags = flags, .name = 0, .align = 8};
  SecRef ref = create_section(section_flags);
  rename_section(ref, name);
  if (key.valid()) {
    make_associative(ref, key);
  }
  return ref;
}

void AssemblerCoff::add_unwind_info(SecRef text,
                                    u32 begin,
                                    u32 end,
                                    std::span<const u8> unwind_info,
                                    SymRef handler,
                                    std::span<const u8> handler_data,
                                    std::span<const HandlerDataReloc> relocs) {
  assert(unwind_info.size() % 4 == 0 && begin < end);
  assert(handler.valid() || (handler_data.empty() && relocs.empty()));
  assert(handler_data.size() % 4 == 0);
  auto create = [this](std::string_view name) {
    TargetInfo::SectionFlags flags{
        .type = 0, .flags = IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ, .name = 0, .align = 4};
    SecRef ref = create_section(flags);
    rename_section(ref, name);
    return ref;
  };
  SecRef pdata = extra(text).pdata, xdata = extra(text).xdata;
  if (!pdata.valid()) {
    const DataSection &text_section = get_section(text);
    const SectionExtra &text_extra = extra(text);
    if (mingw && (text_section.flags & IMAGE_SCN_LNK_COMDAT)) {
      // (GCC's way, which ld.bfd takes: no associative COMDATs)
      std::string_view text_name = sec_name(text);
      size_t dollar = text_name.find('$');
      std::string suffix(dollar == std::string_view::npos ? std::string_view() : text_name.substr(dollar + 1));
      auto [it, inserted] = mingw_unwind_sections.try_emplace(suffix);
      if (inserted) {
        it->second.first = create(".pdata$" + suffix);
        it->second.second = create(".xdata$" + suffix);
        for (SecRef ref : {it->second.first, it->second.second}) {
          get_section(ref).flags |= IMAGE_SCN_LNK_COMDAT;
          SectionExtra &e = extra(ref);
          e.selection = IMAGE_COMDAT_SELECT_ANY;
          e.leaderless = true;
        }
      }
      pdata = it->second.first;
      xdata = it->second.second;
    } else {
      // (an associative COMDAT's are associative to its key's section, as
      // COFF has no chains of them)
      bool comdat = text_section.flags & IMAGE_SCN_LNK_COMDAT;
      SymRef key = text_extra.selection == IMAGE_COMDAT_SELECT_ASSOCIATIVE ? text_extra.comdat_sym : section_symbol(text);
      pdata = create(".pdata");
      xdata = create(".xdata");
      if (comdat) {
        make_associative(pdata, key);
        make_associative(xdata, key);
      }
    }
    SectionExtra &e = extra(text); // (after the sections' extras: a reference made before may dangle)
    e.pdata = pdata;
    e.xdata = xdata;
  }

  DataSection &x = get_section(xdata);
  u32 info_off = x.size();
  x.data.resize_uninitialized(info_off + unwind_info.size());
  std::memcpy(x.data.data() + info_off, unwind_info.data(), unwind_info.size());
  if (handler.valid()) {
    // (the handler's address, then its data, as LLVM's .seh_handler and
    // .seh_handlerdata write them)
    u32 handler_off = x.size();
    x.data.resize_uninitialized(handler_off + 4 + handler_data.size());
    std::memset(x.data.data() + handler_off, 0, 4);
    if (!handler_data.empty()) {
      std::memcpy(x.data.data() + handler_off + 4, handler_data.data(), handler_data.size());
    }
    reloc_sec(xdata, handler, IMAGE_REL_AMD64_ADDR32NB, handler_off, 0);
    for (const HandlerDataReloc &r : relocs) {
      assert(r.off + 4 <= handler_data.size());
      reloc_sec(xdata, r.sym, IMAGE_REL_AMD64_ADDR32NB, handler_off + 4 + r.off, r.addend);
    }
  }

  DataSection &p = get_section(pdata);
  u32 off = p.size();
  p.data.resize_uninitialized(off + sizeof(RuntimeFunction));
  std::memset(p.data.data() + off, 0, sizeof(RuntimeFunction));
  reloc_sec(pdata, section_symbol(text), IMAGE_REL_AMD64_ADDR32NB, off, begin);
  reloc_sec(pdata, section_symbol(text), IMAGE_REL_AMD64_ADDR32NB, off + 4, end);
  reloc_sec(pdata, section_symbol(xdata), IMAGE_REL_AMD64_ADDR32NB, off + 8, info_off);
}

SymRef AssemblerCoff::sym_add(std::string_view name, SymBinding binding, bool function) {
  Sym sym{.name = u32(names.size()), .name_size = u32(name.size()), .binding = binding, .function = function};
  names.append(name);
  names.push_back('\0');
  symbols.push_back(sym);
  assert(symbols.size() < SECTION_SYMBOL);
  return SymRef(symbols.size() - 1);
}

void AssemblerCoff::sym_def(SymRef ref, SecRef sec, u64 pos, u64) {
  assert(!(ref.id() & SECTION_SYMBOL));
  Sym &sym = symbols[ref.id()];
  assert(sym.section == 0 && "cannot redefine symbol");
  assert(pos <= UINT32_MAX);
  sym.section = sec.id();
  sym.value = pos;
}

void AssemblerCoff::sym_copy(SymRef dst, SymRef src, i64 offset) {
  assert(!(src.id() & SECTION_SYMBOL));
  symbols[dst.id()].section = symbols[src.id()].section;
  symbols[dst.id()].value = symbols[src.id()].value + u32(offset);
}

namespace {

/// A section's checksum as LLVM's WinCOFFObjectWriter writes it: JamCRC (the
/// reflected CRC-32 polynomial, no final inversion) from 0, over its data as
/// written (relocations' fields filled), 8 bytes a step (slicing by 8).
struct ChecksumTables {
  u32 t[8][256];
  ChecksumTables() {
    for (u32 i = 0; i < 256; ++i) {
      u32 c = i;
      for (int k = 0; k < 8; ++k) {
        c = (c & 1) ? (c >> 1) ^ 0xedb88320u : c >> 1;
      }
      t[0][i] = c;
    }
    for (u32 i = 0; i < 256; ++i) {
      for (int s = 1; s < 8; ++s) {
        t[s][i] = (t[s - 1][i] >> 8) ^ t[0][t[s - 1][i] & 0xff];
      }
    }
  }
};

u32 section_checksum(const u8 *data, size_t size) {
  static const ChecksumTables tables;
  const auto &t = tables.t;
  u32 crc = 0;
  for (; size >= 8; data += 8, size -= 8) {
    u32 lo, hi;
    std::memcpy(&lo, data, 4); // (little endian, as COFF's targets)
    std::memcpy(&hi, data + 4, 4);
    lo ^= crc;
    crc = t[7][lo & 0xff] ^ t[6][(lo >> 8) & 0xff] ^ t[5][(lo >> 16) & 0xff] ^ t[4][lo >> 24] ^ t[3][hi & 0xff] ^
          t[2][(hi >> 8) & 0xff] ^ t[1][(hi >> 16) & 0xff] ^ t[0][hi >> 24];
  }
  for (; size > 0; ++data, --size) {
    crc = (crc >> 8) ^ t[0][(crc ^ *data) & 0xff];
  }
  return crc;
}

/// The section characteristics' bits of an alignment.
u32 align_flags(u32 align) {
  assert(align != 0 && (align & (align - 1)) == 0 && align <= MAX_SECTION_ALIGN);
  u32 log2 = 0;
  while ((1u << log2) < align) {
    ++log2;
  }
  return IMAGE_SCN_ALIGN_1BYTES * (log2 + 1);
}

/// A long section name's reference to the string table, as LLVM's
/// WinCOFFObjectWriter writes it: `/` and its offset in decimal, or, past 7
/// digits, `//` and it in base 64.
void write_long_section_name(char (&name)[8], u32 offset) {
  std::memset(name, 0, sizeof(name));
  if (offset <= 9'999'999) {
    char text[16]; // (all 8 bytes are the name's: no 0 after 7 digits)
    int size = std::snprintf(text, sizeof(text), "/%u", offset);
    std::memcpy(name, text, size);
    return;
  }
  static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  name[0] = '/';
  name[1] = '/';
  u64 value = offset;
  for (int i = 7; i >= 2; --i) {
    name[i] = alphabet[value % 64];
    value /= 64;
  }
}

} // namespace

std::vector<u8> AssemblerCoff::build_object_file() {
  const auto &info = static_cast<const TargetInfoCoff &>(this->target_info);

  // Section numbers (from 1) of the sections written.
  std::vector<u32> numbers(sections.size(), 0);
  u32 section_count = 0;
  for (size_t i = 0; i < sections.size(); ++i) {
    if (sections[i] && sections[i]->type != SECTION_NOT_WRITTEN) {
      numbers[i] = ++section_count;
    }
  }
  if (section_extras.size() < sections.size()) {
    section_extras.resize(sections.size());
  }
  const bool big = section_count > MAX_SECTIONS_16;
  const u32 symbol_size = big ? sizeof(Symbol32) : sizeof(Symbol16);

  // The string table: its size first, then long names.
  std::string strings(4, '\0');
  auto add_string = [&](std::string_view s) {
    u32 offset = strings.size();
    strings.append(s);
    strings.push_back('\0');
    return offset;
  };

  // Symbol table indices. Each written section's symbol comes first, followed
  // by its COMDAT's leader (the first symbol after a section's that is defined
  // in it leads it); then the other symbols in the order they were made, but
  // for the unnamed local ones, whose relocations are to their section's
  // symbol, and a weak external's default (the absolute 0 it is where nothing
  // defines it) after it, as LLVM's.
  constexpr u32 NONE = ~0u;
  std::vector<u32> section_index(sections.size(), NONE);
  std::vector<u32> symbol_index(symbols.size(), NONE);
  std::vector<u32> order; // (the symbols after the sections' and leaders', by id)
  order.reserve(symbols.size());
  u32 count = 0;
  for (size_t i = 0; i < sections.size(); ++i) {
    if (!numbers[i]) {
      continue;
    }
    section_index[i] = count;
    count += 2; // (with its section definition)
    const SectionExtra &e = section_extras[i];
    if (e.selection && e.selection != IMAGE_COMDAT_SELECT_ASSOCIATIVE && !e.leaderless) {
      u32 leader = e.comdat_sym.id();
      if (!e.comdat_sym.valid() || (leader & SECTION_SYMBOL) || symbols[leader].section != i ||
          symbol_index[leader] != NONE) {
        TPDE_FATAL("a COMDAT section's symbol is not defined in it");
      }
      symbol_index[leader] = count++;
    }
  }
  std::string_view first_external; // (what weak defaults are made unique by)
  for (u32 id = 1; id < symbols.size(); ++id) {
    const Sym &sym = symbols[id];
    if (sym.section && sym.binding != SymBinding::LOCAL && first_external.empty()) {
      first_external = std::string_view(names.data() + sym.name, sym.name_size);
    }
    if (symbol_index[id] != NONE) {
      continue;
    }
    if (sym.binding == SymBinding::LOCAL && sym.name_size == 0) {
      if (!sym.section) {
        TPDE_FATAL("an unnamed local symbol is not defined");
      }
      continue;
    }
    if (sym.section && !numbers[sym.section]) {
      TPDE_FATAL("a symbol is defined in a section that is not written");
    }
    if (!sym.section && sym.binding == SymBinding::LOCAL) {
      TPDE_FATAL("a local symbol is not defined");
    }
    symbol_index[id] = count;
    order.push_back(id);
    count += sym.section || sym.binding != SymBinding::WEAK ? 1 : 3; // (a weak external's aux and default)
  }
  const u32 symbol_count = count;

  // The layout: the header, the section headers, each section's data and
  // relocations, the symbols, the strings.
  const size_t header_size = big ? sizeof(BigObjHeader) : sizeof(FileHeader);
  size_t offset = header_size + sizeof(SectionHeader) * section_count;
  std::vector<SectionHeader> headers(section_count);
  for (size_t i = 0; i < sections.size(); ++i) {
    if (!numbers[i]) {
      continue;
    }
    DataSection &sec = *sections[i];
    SectionHeader &h = headers[numbers[i] - 1];
    std::memset(&h, 0, sizeof(h));
    std::string_view name(section_names.data() + sec.name);
    if (name.size() <= 8) {
      std::memcpy(h.Name, name.data(), name.size());
    } else {
      write_long_section_name(h.Name, add_string(name));
    }
    if (sec.align > MAX_SECTION_ALIGN) {
      TPDE_FATAL("a section's alignment is larger than COFF's largest, 8192");
    }
    h.SizeOfRawData = sec.size();
    if (!sec.is_virtual && sec.size() != 0) {
      h.PointerToRawData = offset;
      offset += sec.size();
    }
    if (!sec.relocs.empty()) {
      h.PointerToRelocations = offset;
      // (more than 0xfffe: the count is in a first relocation of its own)
      bool overflow = sec.relocs.size() >= 0xffff;
      h.NumberOfRelocations = overflow ? 0xffff : sec.relocs.size();
      offset += sizeof(Relocation) * (sec.relocs.size() + overflow);
    }
    h.Characteristics = sec.flags | align_flags(sec.align) |
                        (sec.relocs.size() >= 0xffff ? IMAGE_SCN_LNK_NRELOC_OVFL : 0);
  }
  const size_t symbols_offset = offset;
  offset += size_t(symbol_size) * symbol_count;

  std::vector<u8> out;
  out.reserve(offset + strings.size() + 4096);
  out.resize(offset);

  u32 time = 0;
  if (time_stamp) {
    std::time_t now = std::time(nullptr);
    time = now < 0 || u64(now) > UINT32_MAX ? UINT32_MAX : u32(now);
  }
  if (big) {
    BigObjHeader h{};
    h.Sig1 = IMAGE_FILE_MACHINE_UNKNOWN;
    h.Sig2 = 0xffff;
    h.Version = 2;
    h.Machine = info.machine;
    h.TimeDateStamp = time;
    std::memcpy(h.UUID, BIGOBJ_MAGIC, sizeof(h.UUID));
    h.NumberOfSections = section_count;
    h.PointerToSymbolTable = symbols_offset;
    h.NumberOfSymbols = symbol_count;
    std::memcpy(out.data(), &h, sizeof(h));
  } else {
    FileHeader h{};
    h.Machine = info.machine;
    h.NumberOfSections = section_count;
    h.TimeDateStamp = time;
    h.PointerToSymbolTable = symbols_offset;
    h.NumberOfSymbols = symbol_count;
    std::memcpy(out.data(), &h, sizeof(h));
  }
  std::memcpy(out.data() + header_size, headers.data(), sizeof(SectionHeader) * section_count);

  // Each section's data, with each relocation's addend written in its field,
  // and its relocations; the data's checksum for its definition's record.
  std::vector<u32> checksums(sections.size());
  for (size_t i = 0; i < sections.size(); ++i) {
    if (!numbers[i]) {
      continue;
    }
    DataSection &sec = *sections[i];
    const SectionHeader &h = headers[numbers[i] - 1];
    u8 *data = out.data() + h.PointerToRawData;
    if (h.PointerToRawData) {
      std::memcpy(data, sec.data.data(), sec.size());
    }
    if (sec.relocs.empty()) {
      if (h.PointerToRawData) {
        checksums[i] = section_checksum(data, sec.size());
      }
      continue;
    }
    u8 *write = out.data() + h.PointerToRelocations;
    if (sec.relocs.size() >= 0xffff) {
      Relocation count_entry{.VirtualAddress = u32(sec.relocs.size() + 1), .SymbolTableIndex = 0, .Type = 0};
      std::memcpy(write, &count_entry, sizeof(count_entry));
      write += sizeof(Relocation);
    }
    for (const tpde::Relocation &reloc : sec.relocs) {
      u32 id = reloc.symbol.id();
      i64 addend = reloc.addend;
      u32 index;
      if (id & SECTION_SYMBOL) {
        index = section_index[id & ~SECTION_SYMBOL];
      } else if (symbol_index[id] != NONE) {
        index = symbol_index[id];
      } else {
        // (an unnamed local symbol: its section's symbol and its offset there;
        // kpp: but a section index's field, which is its section's)
        index = section_index[symbols[id].section];
        if (reloc.type != IMAGE_REL_AMD64_SECTION) {
          addend += symbols[id].value;
        }
      }
      if (index == NONE) {
        TPDE_FATAL("a relocation's symbol is in a section that is not written");
      }
      if (sec.is_virtual) {
        TPDE_FATAL("a relocation in a section without data");
      }
      u8 *field = data + reloc.offset;
      switch (reloc.type) {
      case IMAGE_REL_AMD64_ADDR64: {
        std::memcpy(field, &addend, 8);
        break;
      }
      case IMAGE_REL_AMD64_REL32: {
        // (the addend as ELF's: from the field; COFF's: from its end)
        i32 value = i32(addend + 4);
        std::memcpy(field, &value, 4);
        break;
      }
      case IMAGE_REL_AMD64_ADDR32:
      case IMAGE_REL_AMD64_ADDR32NB:
      case IMAGE_REL_AMD64_SECREL: {
        i32 value = i32(addend);
        std::memcpy(field, &value, 4);
        break;
      }
      case IMAGE_REL_AMD64_SECTION: { // (a 16-bit section index)
        u16 value = u16(addend);
        std::memcpy(field, &value, 2);
        break;
      }
      default: TPDE_FATAL("a relocation of a type AssemblerCoff does not write");
      }
      Relocation r{.VirtualAddress = reloc.offset, .SymbolTableIndex = index, .Type = u16(reloc.type)};
      std::memcpy(write, &r, sizeof(r));
      write += sizeof(Relocation);
    }
    checksums[i] = section_checksum(data, sec.size());
  }

  // The symbols.
  u8 *write = out.data() + symbols_offset;
  auto write_symbol = [&](std::string_view name, u32 value, i32 section, u16 type, u8 storage_class, u8 aux) {
    u8 record[sizeof(Symbol32)] = {};
    if (name.size() <= 8) {
      std::memcpy(record, name.data(), name.size());
    } else {
      u32 string = add_string(name);
      std::memcpy(record + 4, &string, 4);
    }
    std::memcpy(record + 8, &value, 4);
    u32 at = 12;
    if (big) {
      std::memcpy(record + at, &section, 4);
      at += 4;
    } else {
      i16 section16 = i16(section);
      std::memcpy(record + at, &section16, 2);
      at += 2;
    }
    std::memcpy(record + at, &type, 2);
    record[at + 2] = storage_class;
    record[at + 3] = aux;
    std::memcpy(write, record, symbol_size);
    write += symbol_size;
  };
  auto write_aux = [&](const void *aux, size_t size) {
    std::memset(write, 0, symbol_size);
    std::memcpy(write, aux, size);
    write += symbol_size;
  };
  auto write_defined = [&](u32 id) {
    const Sym &sym = symbols[id];
    u16 type = sym.function ? IMAGE_SYM_DTYPE_FUNCTION : 0;
    u8 storage = sym.binding == SymBinding::LOCAL ? IMAGE_SYM_CLASS_STATIC : IMAGE_SYM_CLASS_EXTERNAL;
    write_symbol(std::string_view(names.data() + sym.name, sym.name_size), sym.value, i32(numbers[sym.section]), type,
                 storage, 0);
  };
  for (size_t i = 0; i < sections.size(); ++i) {
    if (!numbers[i]) {
      continue;
    }
    const DataSection &sec = *sections[i];
    const SectionHeader &h = headers[numbers[i] - 1];
    const SectionExtra &e = section_extras[i];
    write_symbol(std::string_view(section_names.data() + sec.name), 0, i32(numbers[i]), 0, IMAGE_SYM_CLASS_STATIC, 1);
    u32 number = numbers[i];
    if (e.selection == IMAGE_COMDAT_SELECT_ASSOCIATIVE) {
      SecRef with = sym_section(e.comdat_sym);
      if (!with.valid() || !numbers[with.id()] || !(get_section(with).flags & IMAGE_SCN_LNK_COMDAT)) {
        TPDE_FATAL("an associative section's symbol is not defined in a COMDAT section");
      }
      number = numbers[with.id()];
    }
    AuxSectionDefinition def{};
    def.Length = h.SizeOfRawData;
    def.NumberOfRelocations = h.NumberOfRelocations;
    def.CheckSum = checksums[i];
    def.Number = u16(number);
    def.Selection = e.selection;
    def.NumberHighPart = u16(number >> 16);
    write_aux(&def, sizeof(def));
    if (e.selection && e.selection != IMAGE_COMDAT_SELECT_ASSOCIATIVE && !e.leaderless) {
      write_defined(e.comdat_sym.id());
    }
  }
  for (u32 id : order) {
    const Sym &sym = symbols[id];
    std::string_view name(names.data() + sym.name, sym.name_size);
    if (sym.section) {
      write_defined(id);
    } else if (sym.binding != SymBinding::WEAK) {
      write_symbol(name, 0, IMAGE_SYM_UNDEFINED, 0, IMAGE_SYM_CLASS_EXTERNAL, 0);
    } else {
      write_symbol(name, 0, IMAGE_SYM_UNDEFINED, 0, IMAGE_SYM_CLASS_WEAK_EXTERNAL, 1);
      AuxWeakExternal weak{.TagIndex = symbol_index[id] + 2, .Characteristics = IMAGE_WEAK_EXTERN_SEARCH_ALIAS};
      write_aux(&weak, sizeof(weak));
      std::string default_name = ".weak." + std::string(name) + ".default";
      if (!first_external.empty()) {
        default_name += ".";
        default_name += first_external;
      }
      write_symbol(default_name, 0, IMAGE_SYM_ABSOLUTE, 0, IMAGE_SYM_CLASS_EXTERNAL, 0);
    }
  }
  assert(write == out.data() + symbols_offset + size_t(symbol_size) * symbol_count);

  u32 strings_size = strings.size();
  std::memcpy(strings.data(), &strings_size, 4);
  out.insert(out.end(), strings.begin(), strings.end());
  return out;
}

namespace {

consteval auto get_coff_section_flags() {
  using SectionFlags = Assembler::TargetInfo::SectionFlags;
  constexpr u32 code = IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ;
  constexpr u32 rdata = IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ;
  constexpr u32 data = IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE;
  constexpr u32 bss = IMAGE_SCN_CNT_UNINITIALIZED_DATA | IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE;
  std::array<SectionFlags, unsigned(SectionKind::Max)> flags;
  flags[u8(SectionKind::Text)] = SectionFlags{.type = 0, .flags = code, .name = AssemblerCoff::NAME_TEXT, .align = 16};
  flags[u8(SectionKind::ReadOnly)] = SectionFlags{.type = 0, .flags = rdata, .name = AssemblerCoff::NAME_RDATA};
  // (unwinding reads .pdata and .xdata on Windows)
  flags[u8(SectionKind::EHFrame)] =
      SectionFlags{.type = AssemblerCoff::SECTION_NOT_WRITTEN, .flags = 0, .name = AssemblerCoff::NAME_RDATA, .align = 8};
  flags[u8(SectionKind::LSDA)] =
      SectionFlags{.type = AssemblerCoff::SECTION_NOT_WRITTEN, .flags = 0, .name = AssemblerCoff::NAME_RDATA, .align = 8};
  flags[u8(SectionKind::Data)] = SectionFlags{.type = 0, .flags = data, .name = AssemblerCoff::NAME_DATA};
  // (the loader writes the relocations of read-only data where it needs them)
  flags[u8(SectionKind::DataRelRO)] = SectionFlags{.type = 0, .flags = rdata, .name = AssemblerCoff::NAME_RDATA};
  flags[u8(SectionKind::BSS)] =
      SectionFlags{.type = 0, .flags = bss, .name = AssemblerCoff::NAME_BSS, .has_relocs = false, .is_bss = true};
  // (a thread's data is a copy of the image's .tls section, zeros too)
  flags[u8(SectionKind::ThreadData)] = SectionFlags{.type = 0, .flags = data, .name = AssemblerCoff::NAME_TLS};
  flags[u8(SectionKind::ThreadBSS)] = SectionFlags{.type = 0, .flags = data, .name = AssemblerCoff::NAME_TLS};
  return flags;
}

} // namespace

const AssemblerCoff::TargetInfoCoff AssemblerCoffX64::TARGET_INFO{
    {
        .reloc_pc32 = IMAGE_REL_AMD64_REL32,
        .reloc_abs64 = IMAGE_REL_AMD64_ADDR64,
        .section_flags = get_coff_section_flags(),
    },
    IMAGE_FILE_MACHINE_AMD64,
};

} // namespace tpde::coff
