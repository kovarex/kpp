#pragma once
// ELF relocatable objects (64-bit, little-endian) as the compiler reads and writes them (elfmerge.cpp, elfplaces.cpp,
// elfinplace.cpp): the format's structures, and one object read.
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace elf
{
  struct Header
  {
    unsigned char ident[16];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t programHeaders;
    uint64_t sectionHeaders;
    uint32_t flags;
    uint16_t headerSize;
    uint16_t programHeaderSize;
    uint16_t programHeaderCount;
    uint16_t sectionHeaderSize;
    uint16_t sectionCount;
    uint16_t sectionNames;
  };

  struct SectionHeader
  {
    uint32_t name;
    uint32_t type;
    uint64_t flags;
    uint64_t address;
    uint64_t offset;
    uint64_t size;
    uint32_t link;
    uint32_t info;
    uint64_t alignment;
    uint64_t entrySize;
  };

  struct Symbol
  {
    uint32_t name;
    unsigned char info;
    unsigned char other;
    uint16_t section;
    uint64_t value;
    uint64_t size;
  };

  struct Relocation
  {
    uint64_t offset;
    uint64_t info;
    int64_t addend;
  };

  static_assert(sizeof(Header) == 64 && sizeof(SectionHeader) == 64 && sizeof(Symbol) == 24 && sizeof(Relocation) == 24);

  constexpr uint32_t SHT_PROGBITS = 1, SHT_SYMTAB = 2, SHT_STRTAB = 3, SHT_RELA = 4, SHT_NOBITS = 8, SHT_REL = 9,
                     SHT_GROUP = 17, SHT_SYMTAB_SHNDX = 18, SHT_LLVM_ADDRSIG = 0x6fff4c03;
  constexpr uint64_t SHF_WRITE = 0x1, SHF_ALLOC = 0x2, SHF_EXECINSTR = 0x4, SHF_TLS = 0x400, SHF_EXCLUDE = 0x80000000, SHF_INFO_LINK = 0x40, SHF_LINK_ORDER = 0x80, SHF_GROUP = 0x200;
  constexpr uint32_t SHN_UNDEF = 0, SHN_LORESERVE = 0xff00, SHN_XINDEX = 0xffff;
  constexpr unsigned char STB_GLOBAL = 1, STB_WEAK = 2, STT_NOTYPE = 0, STT_SECTION = 3, STT_FILE = 4;
  constexpr uint32_t GRP_COMDAT = 1;
  inline unsigned char bindingOf(const Symbol& symbol) { return symbol.info >> 4; }
  inline unsigned char typeOf(const Symbol& symbol) { return symbol.info & 0xf; }

  // One object, read.
  struct Input
  {
    std::string_view bytes;
    Header header{};
    std::vector<SectionHeader> sections;
    uint32_t sectionNames = 0;
    uint32_t symbolTable = 0;
    std::vector<Symbol> symbols;
    std::vector<uint32_t> symbolSections; // each symbol's section, an extended index resolved (0: none, or SHN_ABS's kind)
    uint32_t firstGlobal = 1;
    std::vector<uint32_t> relocationsOf; // each section's SHT_RELA section (0: none)

    std::string_view stringAt(uint32_t table, uint64_t offset) const
    {
      const SectionHeader& strings = this->sections[table];
      if (offset >= strings.size)
        return {};
      const char* start = this->bytes.data() + strings.offset + offset;
      return std::string_view(start, strnlen(start, size_t(strings.size - offset)));
    }

    std::string_view sectionName(uint32_t i) const { return this->stringAt(this->sectionNames, this->sections[i].name); }

    std::string_view symbolName(uint32_t i) const
    {
      if (typeOf(this->symbols[i]) == STT_SECTION && this->symbolSections[i] != 0)
        return this->sectionName(this->symbolSections[i]);
      return this->stringAt(this->sections[this->symbolTable].link, this->symbols[i].name);
    }

    std::string_view data(uint32_t i) const
    {
      const SectionHeader& section = this->sections[i];
      return section.type == SHT_NOBITS ? std::string_view() : this->bytes.substr(size_t(section.offset), size_t(section.size));
    }

    bool defined(uint32_t symbol) const { return this->symbols[symbol].section != SHN_UNDEF; }
  };

  template <class T>
  bool readArray(std::string_view bytes, uint64_t offset, uint64_t count, std::vector<T>& out)
  {
    if (offset > bytes.size() || count > (bytes.size() - offset) / sizeof(T))
      return false;
    out.resize(size_t(count));
    if (count)
      memcpy(out.data(), bytes.data() + offset, size_t(count) * sizeof(T));
    return true;
  }

  // An object's section headers. One of SHN_LORESERVE sections or more has their number in the first one: its header says 0.
  inline bool readSections(std::string_view bytes, const Header& header, std::vector<SectionHeader>& sections)
  {
    return readArray(bytes, header.sectionHeaders, 1, sections) &&
           readArray(bytes, header.sectionHeaders, header.sectionCount ? header.sectionCount : sections[0].size, sections);
  }

  inline bool read(std::string_view bytes, Input& in, const std::string& which, std::string& error)
  {
    in.bytes = bytes;
    if (bytes.size() < sizeof(Header) || memcmp(bytes.data(), "\x7f" "ELF", 4) != 0)
      return error = which + " is not an ELF object", false;
    memcpy(&in.header, bytes.data(), sizeof(Header));
    if (in.header.ident[4] != 2 || in.header.ident[5] != 1 || in.header.type != 1)
      return error = which + " is not a 64-bit little-endian relocatable object", false;
    if (!readSections(bytes, in.header, in.sections))
      return error = which + "'s section headers are outside it", false;
    const uint64_t count = in.sections.size();
    if (count == 0)
      return error = which + " has no sections", false;
    in.sectionNames = in.header.sectionNames == SHN_XINDEX ? in.sections[0].link : in.header.sectionNames;
    if (in.sectionNames >= count)
      return error = which + " has no section names", false;
    in.relocationsOf.assign(size_t(count), 0);
    uint32_t extended = 0;
    for (uint32_t i = 1; i < count; ++i)
    {
      const SectionHeader& section = in.sections[i];
      if (section.type != SHT_NOBITS && (section.offset > bytes.size() || section.size > bytes.size() - section.offset))
        return error = which + "'s section " + std::to_string(i) + " is outside it", false;
      if (section.type == SHT_SYMTAB)
        in.symbolTable = i;
      else if (section.type == SHT_SYMTAB_SHNDX)
        extended = i;
      else if (section.type == SHT_REL)
        return error = which + " has a relocation section without addends (" + std::string(in.sectionName(i)) + ")", false;
      else if (section.type == SHT_RELA && section.info < count)
        in.relocationsOf[section.info] = i;
    }
    if (!in.symbolTable)
      return error = which + " has no symbol table", false;
    const SectionHeader& table = in.sections[in.symbolTable];
    if (table.link >= count || !readArray(bytes, table.offset, table.size / sizeof(Symbol), in.symbols) || in.symbols.empty())
      return error = which + "'s symbol table is broken", false;
    in.firstGlobal = table.info;
    std::vector<uint32_t> extendedIndices;
    if (extended && !readArray(bytes, in.sections[extended].offset, in.symbols.size(), extendedIndices))
      return error = which + "'s extended section indices are broken", false;
    in.symbolSections.resize(in.symbols.size());
    for (size_t i = 0; i < in.symbols.size(); ++i)
    {
      uint16_t index = in.symbols[i].section;
      uint32_t section = index == SHN_XINDEX && extended ? extendedIndices[i] : index >= SHN_LORESERVE ? 0 : index;
      if (section >= count)
        return error = which + "'s symbol " + std::to_string(i) + " is in no section of it", false;
      in.symbolSections[i] = section;
    }
    return true;
  }

  // A section's words (a group's flags and members).
  inline std::vector<uint32_t> words(std::string_view data)
  {
    std::vector<uint32_t> out(data.size() / 4);
    if (!out.empty())
      memcpy(out.data(), data.data(), out.size() * 4);
    return out;
  }
}
