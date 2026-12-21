// Two COFF objects of one module made into one (coffmerge.hpp).
#include "coffmerge.hpp"

#ifdef KPP_WITH_LLVM
#include "coffmergecv.hpp"
#endif

#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{
  constexpr unsigned char BIG_OBJECT_CLASS[16] = {0xc7, 0xa1, 0xba, 0xd1, 0xee, 0xba, 0xa9, 0x4b,
                                                  0xaf, 0x20, 0xfa, 0xf6, 0x6a, 0xa4, 0xdc, 0xb8};
  constexpr size_t PLAIN_HEADER = 20, BIG_HEADER = 56, SECTION_HEADER = 40, RELOCATION = 10;
  constexpr uint32_t MOST_PLAIN_SECTIONS = 65279; // (section numbers from 0xff00 are reserved: /bigobj past it)
  constexpr uint32_t SCN_CNT_UNINITIALIZED_DATA = 0x80, SCN_LNK_COMDAT = 0x1000, SCN_LNK_NRELOC_OVFL = 0x01000000;
  constexpr uint8_t CLASS_EXTERNAL = 2, CLASS_STATIC = 3, CLASS_LABEL = 6, CLASS_FILE = 103, CLASS_WEAK_EXTERNAL = 105;
  constexpr uint8_t SELECT_NODUPLICATES = 1, SELECT_ANY = 2, SELECT_SAME_SIZE = 3, SELECT_EXACT_MATCH = 4, SELECT_ASSOCIATIVE = 5,
                    SELECT_LARGEST = 6;
  constexpr int32_t SECTION_UNDEFINED = 0, SECTION_ABSOLUTE = -1, SECTION_DEBUG = -2;
  constexpr uint32_t NONE = 0xffffffffu;

  uint16_t read16(std::string_view b, size_t at)
  {
    uint16_t v;
    memcpy(&v, b.data() + at, 2);
    return v;
  }

  uint32_t read32(std::string_view b, size_t at)
  {
    uint32_t v;
    memcpy(&v, b.data() + at, 4);
    return v;
  }

  void append16(std::string& out, uint16_t v) { out.append(reinterpret_cast<const char*>(&v), 2); }
  void append32(std::string& out, uint32_t v) { out.append(reinterpret_cast<const char*>(&v), 4); }

  // A section's checksum as LLVM's object writer computes it (JamCRC from 0), for a section the merge writes anew.
  uint32_t checksum(std::string_view data)
  {
    uint32_t crc = 0;
    for (char byte : data)
    {
      crc ^= uint8_t(byte);
      for (int k = 0; k < 8; ++k)
        crc = (crc & 1) ? (crc >> 1) ^ 0xedb88320u : crc >> 1;
    }
    return crc;
  }

  struct Relocation
  {
    uint32_t address = 0;
    uint32_t symbol = 0;
    uint16_t type = 0;
  };

  struct Section
  {
    std::string_view name;
    uint32_t virtualSize = 0;
    uint32_t virtualAddress = 0;
    uint32_t rawSize = 0;
    uint32_t characteristics = 0;
    std::string_view data; // (none for uninitialized data)
    std::vector<Relocation> relocations;
    uint32_t definition = NONE; // its section definition symbol's index (a static symbol with the record below)
    uint32_t length = 0;        // the definition's record: Length, NumberOfRelocations, NumberOfLinenumbers, CheckSum,
    uint16_t relocationCount = 0; //   Number (the section a COMDAT section is associative to, from 1), Selection
    uint16_t lineCount = 0;
    uint32_t checksum = 0;
    uint32_t associated = 0;
    uint8_t selection = 0;
    uint32_t leader = NONE; // a COMDAT section's symbol: the first after its definition in it (not an associative one's)
  };

  struct Symbol
  {
    std::string_view name;
    uint32_t value = 0;
    int32_t section = 0;
    uint16_t type = 0;
    uint8_t storageClass = 0;
    uint8_t auxCount = 0;
    std::string_view aux; // its auxiliary records, as they are
    bool isAux = false;   // (a record of the symbol before)
  };

  // One object, read.
  struct Input
  {
    std::string_view bytes;
    std::string which;
    bool big = false;
    uint16_t machine = 0;
    uint32_t timestamp = 0;
    uint16_t characteristics = 0;
    size_t recordSize = 18;
    std::vector<Section> sections; // (section number i + 1)
    std::vector<Symbol> symbols;   // by record index: auxiliary records too, marked
    std::string_view strings;

    bool fail(std::string& error, const std::string& what) const
    {
      error = this->which + " " + what;
      return false;
    }

    // The section of symbol s, from 0, or NONE (undefined, absolute, debug).
    uint32_t sectionOf(uint32_t s) const { return this->symbols[s].section > 0 ? uint32_t(this->symbols[s].section - 1) : NONE; }

    bool isSectionDefinition(uint32_t s) const
    {
      uint32_t section = this->sectionOf(s);
      return section != NONE && this->sections[section].definition == s;
    }
  };

  // A name of the string table at offset.
  bool stringAt(const Input& in, uint64_t offset, std::string_view& name)
  {
    if (offset < 4 || offset >= in.strings.size())
      return false;
    const char* start = in.strings.data() + offset;
    name = std::string_view(start, strnlen(start, size_t(in.strings.size() - offset)));
    return true;
  }

  bool readSectionName(const Input& in, const char* raw, std::string_view& name)
  {
    std::string_view field(raw, strnlen(raw, 8));
    if (field.size() < 2 || field[0] != '/')
    {
      name = field;
      return true;
    }
    uint64_t offset = 0;
    if (field[1] == '/') // ("//" and 6 digits of base 64, an offset past 9,999,999)
    {
      for (char c : field.substr(2))
      {
        int digit = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (digit < 0)
          return false;
        offset = offset * 64 + uint64_t(digit);
      }
    }
    else
      for (char c : field.substr(1))
      {
        if (c < '0' || c > '9')
          return false;
        offset = offset * 10 + uint64_t(c - '0');
      }
    return stringAt(in, offset, name);
  }

  bool read(std::string_view bytes, Input& in, std::string& error)
  {
    in.bytes = bytes;
    size_t headers = 0;
    uint32_t sectionCount = 0, symbolTable = 0, symbolCount = 0;
    if (bytes.size() >= BIG_HEADER && read16(bytes, 0) == 0 && read16(bytes, 2) == 0xffff)
    {
      if (read16(bytes, 4) < 2 || memcmp(bytes.data() + 12, BIG_OBJECT_CLASS, 16) != 0)
        return in.fail(error, "is not a COFF object (an import library's member?)");
      in.big = true;
      in.machine = read16(bytes, 6);
      in.timestamp = read32(bytes, 8);
      sectionCount = read32(bytes, 44);
      symbolTable = read32(bytes, 48);
      symbolCount = read32(bytes, 52);
      headers = BIG_HEADER;
      in.recordSize = 20;
    }
    else
    {
      if (bytes.size() < PLAIN_HEADER)
        return in.fail(error, "is not a COFF object");
      in.machine = read16(bytes, 0);
      sectionCount = read16(bytes, 2);
      in.timestamp = read32(bytes, 4);
      symbolTable = read32(bytes, 8);
      symbolCount = read32(bytes, 12);
      if (read16(bytes, 16) != 0)
        return in.fail(error, "has an optional header: it is an image, not an object");
      in.characteristics = read16(bytes, 18);
      headers = PLAIN_HEADER;
    }
    if (in.machine == 0)
      return in.fail(error, "is not a COFF object of a machine");
    // The symbol table, then the string table (its size first, itself counted).
    if (symbolTable > bytes.size() || uint64_t(symbolCount) * in.recordSize > bytes.size() - symbolTable)
      return in.fail(error, "has its symbol table outside it");
    size_t stringsAt = symbolTable + size_t(symbolCount) * in.recordSize;
    if (stringsAt + 4 <= bytes.size())
    {
      uint32_t size = read32(bytes, stringsAt);
      if (size < 4 || size > bytes.size() - stringsAt)
        return in.fail(error, "has its string table outside it");
      in.strings = bytes.substr(stringsAt, size);
    }
    if (headers + uint64_t(sectionCount) * SECTION_HEADER > bytes.size())
      return in.fail(error, "has its section headers outside it");
    in.sections.resize(sectionCount);
    for (uint32_t i = 0; i < sectionCount; ++i)
    {
      size_t at = headers + size_t(i) * SECTION_HEADER;
      Section& section = in.sections[i];
      if (!readSectionName(in, bytes.data() + at, section.name))
        return in.fail(error, "has a section name outside its string table (section " + std::to_string(i + 1) + ")");
      section.virtualSize = read32(bytes, at + 8);
      section.virtualAddress = read32(bytes, at + 12);
      section.rawSize = read32(bytes, at + 16);
      uint32_t rawPointer = read32(bytes, at + 20), relocations = read32(bytes, at + 24), lines = read32(bytes, at + 28);
      uint32_t relocationCount = read16(bytes, at + 32);
      section.characteristics = read32(bytes, at + 36);
      std::string name(section.name);
      if (lines != 0 || read16(bytes, at + 34) != 0)
        return in.fail(error, "has COFF line numbers in section " + name + ", which the merge does not handle");
      if (!(section.characteristics & SCN_CNT_UNINITIALIZED_DATA) && section.rawSize != 0)
      {
        if (rawPointer > bytes.size() || section.rawSize > bytes.size() - rawPointer)
          return in.fail(error, "has section " + name + "'s data outside it");
        section.data = bytes.substr(rawPointer, section.rawSize);
      }
      bool overflow = (section.characteristics & SCN_LNK_NRELOC_OVFL) && relocationCount == 0xffff;
      if (overflow) // (the count in the first relocation's address, itself counted)
      {
        if (relocations > bytes.size() || bytes.size() - relocations < RELOCATION)
          return in.fail(error, "has section " + name + "'s relocations outside it");
        relocationCount = read32(bytes, relocations);
        if (relocationCount == 0)
          return in.fail(error, "has section " + name + "'s relocation count broken");
      }
      if (relocations > bytes.size() || uint64_t(relocationCount) * RELOCATION > bytes.size() - relocations)
        return in.fail(error, "has section " + name + "'s relocations outside it");
      for (uint32_t r = overflow ? 1 : 0; r < relocationCount; ++r)
      {
        size_t entry = relocations + size_t(r) * RELOCATION;
        section.relocations.push_back({read32(bytes, entry), read32(bytes, entry + 4), read16(bytes, entry + 8)});
      }
    }
    in.symbols.resize(symbolCount);
    for (uint32_t s = 0; s < symbolCount; ++s)
    {
      size_t at = symbolTable + size_t(s) * in.recordSize;
      Symbol& symbol = in.symbols[s];
      if (read32(bytes, at) == 0)
      {
        if (!stringAt(in, read32(bytes, at + 4), symbol.name))
          return in.fail(error, "has symbol " + std::to_string(s) + "'s name outside its string table");
      }
      else
        symbol.name = std::string_view(bytes.data() + at, strnlen(bytes.data() + at, 8));
      symbol.value = read32(bytes, at + 8);
      if (in.big)
      {
        symbol.section = int32_t(read32(bytes, at + 12));
        symbol.type = read16(bytes, at + 16);
        symbol.storageClass = uint8_t(bytes[at + 18]);
        symbol.auxCount = uint8_t(bytes[at + 19]);
      }
      else
      {
        uint16_t section = read16(bytes, at + 12); // (unsigned to 65,279; 0xffff absolute, 0xfffe debug)
        symbol.section = section >= 0xff00 ? int32_t(int16_t(section)) : int32_t(section);
        symbol.type = read16(bytes, at + 14);
        symbol.storageClass = uint8_t(bytes[at + 16]);
        symbol.auxCount = uint8_t(bytes[at + 17]);
      }
      std::string name(symbol.name);
      if (uint64_t(s) + symbol.auxCount >= symbolCount)
        return in.fail(error, "has symbol " + name + "'s auxiliary records outside its symbol table");
      symbol.aux = bytes.substr(at + in.recordSize, size_t(symbol.auxCount) * in.recordSize);
      if (symbol.section > int32_t(sectionCount) || symbol.section < SECTION_DEBUG)
        return in.fail(error, "has symbol " + name + " in no section of it");
      switch (symbol.storageClass)
      {
        case CLASS_FILE:
          break;
        case CLASS_STATIC:
        case CLASS_LABEL:
          if (symbol.storageClass == CLASS_STATIC && symbol.auxCount == 1 && symbol.section > 0 && symbol.value == 0)
          {
            // A section definition: Length, NumberOfRelocations, NumberOfLinenumbers, CheckSum, Number, Selection, and in
            // the big form Number's high half.
            Section& section = in.sections[size_t(symbol.section - 1)];
            if (section.definition != NONE)
              return in.fail(error, "defines section " + std::string(section.name) + " twice");
            section.definition = s;
            section.length = read32(symbol.aux, 0);
            section.relocationCount = read16(symbol.aux, 4);
            section.lineCount = read16(symbol.aux, 6);
            section.checksum = read32(symbol.aux, 8);
            section.selection = uint8_t(symbol.aux[14]);
            section.associated = read16(symbol.aux, 12) | (in.big ? uint32_t(read16(symbol.aux, 16)) << 16 : 0);
          }
          else if (symbol.auxCount != 0)
            return in.fail(error, "has symbol " + name + " with auxiliary records the merge does not know");
          break;
        case CLASS_EXTERNAL: // (undefined with a value: a common symbol of that size)
          if (symbol.auxCount != 0)
            return in.fail(error, "has symbol " + name + " with auxiliary records the merge does not know (a function's)");
          break;
        case CLASS_WEAK_EXTERNAL:
          if (symbol.auxCount != 1 || symbol.section != SECTION_UNDEFINED)
            return in.fail(error, "has weak external " + name + " broken");
          if (read32(symbol.aux, 0) >= symbolCount)
            return in.fail(error, "has weak external " + name + "'s default outside its symbol table");
          break;
        default:
          return in.fail(error, "has symbol " + name + " of storage class " + std::to_string(symbol.storageClass) +
                                  ", which the merge does not handle");
      }
      for (uint8_t k = 0; k < symbol.auxCount; ++k)
        in.symbols[++s].isAux = true;
    }
    for (Section& section : in.sections)
      for (const Relocation& relocation : section.relocations)
        if (relocation.symbol >= symbolCount || in.symbols[relocation.symbol].isAux)
          return in.fail(error, "has a relocation of section " + std::string(section.name) + " that names no symbol");
    // A COMDAT section's leader: the first symbol of it after its definition.
    for (uint32_t s = 0; s < symbolCount; ++s)
    {
      const Symbol& symbol = in.symbols[s];
      if (symbol.isAux || symbol.section <= 0)
        continue;
      Section& section = in.sections[size_t(symbol.section - 1)];
      if (section.definition < s && section.leader == NONE)
        section.leader = s;
    }
    for (uint32_t i = 0; i < sectionCount; ++i)
    {
      Section& section = in.sections[i];
      if (!(section.characteristics & SCN_LNK_COMDAT))
      {
        section.leader = NONE;
        continue;
      }
      if (section.definition == NONE)
        return in.fail(error, "has COMDAT section " + std::string(section.name) + " without its definition symbol");
      if (section.selection == SELECT_ASSOCIATIVE)
      {
        if (section.associated == 0 || section.associated > sectionCount || section.associated == i + 1)
          return in.fail(error, "has COMDAT section " + std::string(section.name) + " associative to no section of it");
        section.leader = NONE;
        continue;
      }
      if (section.selection < SELECT_NODUPLICATES || section.selection > SELECT_LARGEST)
        return in.fail(error, "has COMDAT section " + std::string(section.name) + " of selection " + std::to_string(section.selection) +
                                ", which the merge does not handle");
      // (no leader: MinGW's .pdata$NAME and .xdata$NAME of a function in a COMDAT, which GNU's assembler writes without
      // one, and a linker takes as associative to the section of the function so named)
    }
    return true;
  }

  bool isCodeView(std::string_view name) { return name == ".debug$S" || name == ".debug$T" || name == ".debug$P" || name == ".debug$H"; }

  // How an external name of an object is there.
  enum class Kind
  {
    Undefined,
    Weak,      // a weak external (its default the record names)
    Common,    // (undefined, its value the size)
    Defined,   // in a section kept, absolute or debug
    InDropped, // in a COMDAT section left out (the first object's of the same leader defines it, or nothing does)
  };
}

bool mergeCoffObjects(std::string_view first, std::string_view second, const std::unordered_set<std::string_view>& localNames,
                      std::string& merged, std::string& error)
{
  Input in[2];
  in[0].which = "the first object";
  in[1].which = "the second object";
  if (!read(first, in[0], error) || !read(second, in[1], error))
    return false;
  if (in[0].machine != in[1].machine)
    return error = "the two objects are of two machines", false;

  // The sections left out: the second's COMDAT section of a leader the first has too, with the sections associative to
  // it; every .drectve but the first (its text holds all of theirs); .llvm_addrsig.
  std::vector<char> dropped[2] = {std::vector<char>(in[0].sections.size()), std::vector<char>(in[1].sections.size())};
  bool codeView[2] = {false, false};
  std::string directives;
  int directivesIn = -1;
  uint32_t directivesAt = NONE;
  for (int x = 0; x < 2; ++x)
    for (uint32_t i = 0; i < in[x].sections.size(); ++i)
    {
      const Section& section = in[x].sections[i];
      if (section.name == ".llvm_addrsig")
        dropped[x][i] = 1;
      else if (section.name == ".llvm.call-graph-profile")
        return in[x].fail(error, "has .llvm.call-graph-profile, whose symbol indices the merge does not rewrite");
      else if (section.name == ".drectve")
      {
        if (section.characteristics & SCN_LNK_COMDAT)
          return in[x].fail(error, "has a .drectve section in a COMDAT");
        if (directivesIn < 0)
        {
          directivesIn = x;
          directivesAt = i;
        }
        else
          dropped[x][i] = 1;
        if (!directives.empty() && !section.data.empty())
          directives += ' ';
        directives.append(section.data);
      }
      else if (isCodeView(section.name))
        codeView[x] = true;
    }
  std::unordered_map<std::string_view, uint32_t> comdatOfFirst; // (by its leader's name: an external leader's)
  std::unordered_set<std::string_view> leaderlessOfFirst;        // (by the section's name)
  auto leaderless = [](const Section& section)
  { return (section.characteristics & SCN_LNK_COMDAT) && section.selection != SELECT_ASSOCIATIVE && section.leader == NONE; };
  for (uint32_t i = 0; i < in[0].sections.size(); ++i)
  {
    const Section& section = in[0].sections[i];
    if (section.leader != NONE && in[0].symbols[section.leader].storageClass == CLASS_EXTERNAL)
      comdatOfFirst.emplace(in[0].symbols[section.leader].name, i);
    else if (leaderless(section))
      leaderlessOfFirst.insert(section.name);
  }
  for (uint32_t i = 0; i < in[1].sections.size(); ++i)
  {
    const Section& section = in[1].sections[i];
    if (leaderless(section) && leaderlessOfFirst.count(section.name))
      return error = "both objects have COMDAT section " + std::string(section.name) + " without a symbol (the unwind data of one function)", false;
    if (section.leader == NONE || in[1].symbols[section.leader].storageClass != CLASS_EXTERNAL)
      continue;
    std::string_view leader = in[1].symbols[section.leader].name;
    auto other = comdatOfFirst.find(leader);
    if (other == comdatOfFirst.end())
      continue;
    const Section& kept = in[0].sections[other->second];
    std::string named = "COMDAT section " + std::string(section.name) + " of " + std::string(leader);
    if (kept.selection != section.selection)
      return error = "both objects have " + named + ", of two selections (" + std::to_string(kept.selection) + " and " +
                     std::to_string(section.selection) + ")", false;
    switch (section.selection)
    {
      case SELECT_NODUPLICATES:
        return error = "both objects define " + std::string(leader) + " (" + named + ", whose selection is no duplicates)", false;
      case SELECT_SAME_SIZE:
        if (kept.rawSize != section.rawSize)
          return error = "both objects have " + named + ", of the same size by its selection, and of two sizes", false;
        break;
      case SELECT_EXACT_MATCH:
        if (kept.data != section.data || kept.rawSize != section.rawSize)
          return error = "both objects have " + named + ", of the same contents by its selection, and of two", false;
        break;
      case SELECT_LARGEST:
        if (kept.rawSize != section.rawSize)
          return error = "both objects have " + named + ", the largest kept by its selection, which the merge does not choose", false;
        break;
      case SELECT_ANY: // (the first's, as a linker keeps one of any)
        break;
    }
    dropped[1][i] = 1;
  }
  for (int x = 0; x < 2; ++x)
    for (bool changed = true; changed;)
    {
      changed = false;
      for (uint32_t i = 0; i < in[x].sections.size(); ++i)
      {
        const Section& section = in[x].sections[i];
        if (!dropped[x][i] && (section.characteristics & SCN_LNK_COMDAT) && section.selection == SELECT_ASSOCIATIVE &&
            dropped[x][section.associated - 1])
          dropped[x][i] = changed = true;
      }
    }

  // CodeView in both: made one (coffmergecv.cpp). The sections whose bytes change, by (object, section).
  std::unordered_map<uint64_t, std::string> rewritten;
  auto key = [](int x, uint32_t i) { return (uint64_t(x) << 32) | i; };
  if (codeView[0] && codeView[1])
  {
#ifdef KPP_WITH_LLVM
    CodeViewHalf halves[2];
    uint32_t typesAt[2] = {NONE, NONE};
    std::vector<uint32_t> symbolsAt[2];
    for (int x = 0; x < 2; ++x)
      for (uint32_t i = 0; i < in[x].sections.size(); ++i)
      {
        const Section& section = in[x].sections[i];
        if (dropped[x][i] || !isCodeView(section.name))
          continue;
        if (section.name == ".debug$P" || section.name == ".debug$H")
          return in[x].fail(error, "has " + std::string(section.name) + ", which the merge of two objects' CodeView does not write");
        if (section.name == ".debug$T")
        {
          if (typesAt[x] != NONE)
            return in[x].fail(error, "has two .debug$T sections");
          if (section.characteristics & SCN_LNK_COMDAT || !section.relocations.empty())
            return in[x].fail(error, "has a .debug$T section in a COMDAT or with relocations, which the merge does not handle");
          typesAt[x] = i;
          halves[x].hasTypes = true;
          halves[x].types = section.data;
          continue;
        }
        CodeViewSection symbols;
        symbols.data = section.data;
        symbols.comdat = (section.characteristics & SCN_LNK_COMDAT) != 0;
        for (const Relocation& relocation : section.relocations)
          symbols.relocations.push_back(relocation.address);
        halves[x].symbols.push_back(std::move(symbols));
        symbolsAt[x].push_back(i);
      }
    std::string types;
    if (!mergeCodeView(halves[0], halves[1], types, error))
      return false;
    for (int x = 0; x < 2; ++x)
      for (size_t k = 0; k < halves[x].symbols.size(); ++k)
      {
        CodeViewSection& symbols = halves[x].symbols[k];
        if (!symbols.rewritten)
          continue;
        // (one left with its signature alone, as the second's own section is once its names of the object and the
        // compiler are left out and its file checksums and strings join the first's, is left out too: link.exe takes an
        // object with an empty .debug$S for one of corrupt debug information, LNK4209, and links it without any)
        if (symbols.bytes.size() <= 4 && symbols.relocations.empty())
        {
          dropped[x][symbolsAt[x][k]] = 1;
          continue;
        }
        Section& section = in[x].sections[symbolsAt[x][k]];
        for (size_t r = 0; r < section.relocations.size(); ++r)
          section.relocations[r].address = symbols.relocations[r];
        rewritten.emplace(key(x, symbolsAt[x][k]), std::move(symbols.bytes));
      }
    if (halves[0].hasTypes && halves[1].hasTypes) // (the second's records are the first's .debug$T's now)
    {
      rewritten.emplace(key(0, typesAt[0]), std::move(types));
      dropped[1][typesAt[1]] = 1;
    }
#else
    return error = "both objects have CodeView (.debug$S, .debug$T), which a kpp without LLVM does not make one (coffmerge.hpp)", false;
#endif
  }

  // The merged object's sections: the first's kept, then the second's, numbered from 1.
  std::vector<uint32_t> newSection[2] = {std::vector<uint32_t>(in[0].sections.size()), std::vector<uint32_t>(in[1].sections.size())};
  std::vector<std::pair<int, uint32_t>> order;
  for (int x = 0; x < 2; ++x)
    for (uint32_t i = 0; i < in[x].sections.size(); ++i)
      if (!dropped[x][i])
      {
        order.emplace_back(x, i);
        newSection[x][i] = uint32_t(order.size());
      }
  const bool big = order.size() > MOST_PLAIN_SECTIONS;
  const size_t recordSize = big ? 20 : 18;

  // The symbols: each object's, in order, but the external names already given (one symbol each, at its chosen record) and
  // those of the sections left out.
  auto kindOf = [&](int x, uint32_t s)
  {
    const Symbol& symbol = in[x].symbols[s];
    if (symbol.storageClass == CLASS_WEAK_EXTERNAL)
      return Kind::Weak;
    if (symbol.section == SECTION_UNDEFINED)
      return symbol.value != 0 ? Kind::Common : Kind::Undefined;
    uint32_t section = in[x].sectionOf(s);
    return section != NONE && dropped[x][section] ? Kind::InDropped : Kind::Defined;
  };
  auto isExternal = [&](int x, uint32_t s)
  {
    uint8_t storageClass = in[x].symbols[s].storageClass;
    return storageClass == CLASS_EXTERNAL || storageClass == CLASS_WEAK_EXTERNAL;
  };
  // The module's names of local linkage each object defines, as static symbols.
  std::unordered_map<std::string_view, uint32_t> localByName[2];
  for (int x = 0; x < 2; ++x)
    for (uint32_t s = 0; s < in[x].symbols.size(); ++s)
    {
      const Symbol& symbol = in[x].symbols[s];
      if (symbol.isAux || symbol.storageClass != CLASS_STATIC || in[x].isSectionDefinition(s) || symbol.section <= 0 ||
          dropped[x][size_t(symbol.section - 1)] || !localNames.count(symbol.name))
        continue;
      if (!localByName[x].emplace(symbol.name, s).second)
        return in[x].fail(error, "has two static symbols named " + std::string(symbol.name));
    }
  // Each external name's chosen record: its definition, else a weak external, else a common symbol, else the first
  // reference.
  struct Chosen
  {
    int x = 0;
    uint32_t s = 0;
    Kind kind = Kind::Undefined;
  };
  std::unordered_map<std::string_view, Chosen> chosen;
  auto rank = [](Kind kind) { return kind == Kind::Defined ? 3 : kind == Kind::Common ? 2 : kind == Kind::Weak ? 1 : 0; };
  for (int x = 0; x < 2; ++x)
    for (uint32_t s = 0; s < in[x].symbols.size(); ++s)
    {
      const Symbol& symbol = in[x].symbols[s];
      if (symbol.isAux || !isExternal(x, s))
        continue;
      Kind kind = kindOf(x, s);
      if (kind == Kind::Undefined && localByName[1 - x].count(symbol.name))
        continue; // (the other's static symbol)
      if (kind == Kind::InDropped)
        continue;
      auto [at, added] = chosen.emplace(symbol.name, Chosen{x, s, kind});
      if (added)
        continue;
      Chosen& known = at->second;
      if (kind == Kind::Defined && known.kind == Kind::Defined)
        return error = "both objects define " + std::string(symbol.name), false;
      if (kind == Kind::Common && known.kind == Kind::Common)
        return error = "both objects have " + std::string(symbol.name) + " as a common symbol, which the merge does not make one", false;
      if ((kind == Kind::Common && known.kind == Kind::Defined) || (kind == Kind::Defined && known.kind == Kind::Common))
        return error = "one object defines " + std::string(symbol.name) + " and the other has it as a common symbol", false;
      if (rank(kind) > rank(known.kind))
        known = Chosen{x, s, kind};
    }
  // A name defined in a COMDAT section left out alone: the first's section of the same leader does not define it.
  for (int x = 0; x < 2; ++x)
    for (uint32_t s = 0; s < in[x].symbols.size(); ++s)
      if (!in[x].symbols[s].isAux && isExternal(x, s) && kindOf(x, s) == Kind::InDropped && !chosen.count(in[x].symbols[s].name))
        return error = "the second object's COMDAT section " + std::string(in[x].sections[in[x].sectionOf(s)].name) + " defines " +
                       std::string(in[x].symbols[s].name) + ", which the first's of the same symbol does not", false;
  // @feat.00: one, absent being 0.
  uint32_t features[2] = {0, 0};
  uint32_t featuresAt[2] = {NONE, NONE};
  for (int x = 0; x < 2; ++x)
    for (uint32_t s = 0; s < in[x].symbols.size(); ++s)
      if (!in[x].symbols[s].isAux && in[x].symbols[s].name == "@feat.00" && in[x].symbols[s].storageClass == CLASS_STATIC &&
          in[x].symbols[s].section == SECTION_ABSOLUTE)
      {
        if (featuresAt[x] != NONE)
          return in[x].fail(error, "has two @feat.00 symbols");
        featuresAt[x] = s;
        features[x] = in[x].symbols[s].value;
      }
  if (features[0] != features[1])
    return error = "the objects' @feat.00 are not the same (" + std::to_string(features[0]) + " and " + std::to_string(features[1]) +
                   "): their features would be claimed for both", false;
  bool firstHasFile = false;
  for (const Symbol& symbol : in[0].symbols)
    firstHasFile = firstHasFile || (!symbol.isAux && symbol.storageClass == CLASS_FILE);

  // The records written, and each input symbol's index among them (NONE: left out; an external name's other records and
  // a reference to the other's static symbol are mapped after).
  std::vector<uint32_t> newSymbol[2] = {std::vector<uint32_t>(in[0].symbols.size(), NONE), std::vector<uint32_t>(in[1].symbols.size(), NONE)};
  struct Written
  {
    int x;
    uint32_t s;
    uint32_t index;
  };
  std::vector<Written> written;
  uint32_t records = 0;
  auto auxRecordsOf = [&](int x, uint32_t s) -> uint32_t
  {
    const Symbol& symbol = in[x].symbols[s];
    if (symbol.storageClass != CLASS_FILE)
      return symbol.auxCount;
    size_t length = strnlen(symbol.aux.data(), symbol.aux.size());
    return uint32_t((length + recordSize - 1) / recordSize);
  };
  for (int x = 0; x < 2; ++x)
    for (uint32_t s = 0; s < in[x].symbols.size(); ++s)
    {
      const Symbol& symbol = in[x].symbols[s];
      if (symbol.isAux)
        continue;
      bool keep = true;
      if (isExternal(x, s))
      {
        auto at = chosen.find(symbol.name);
        keep = at != chosen.end() && at->second.x == x && at->second.s == s;
      }
      else if (symbol.storageClass == CLASS_FILE)
        keep = x == 0 || !firstHasFile;
      else if (x == 1 && s == featuresAt[1] && featuresAt[0] != NONE)
        keep = false;
      else if (uint32_t section = in[x].sectionOf(s); section != NONE && dropped[x][section])
        keep = false;
      if (!keep)
        continue;
      newSymbol[x][s] = records;
      written.push_back({x, s, records});
      records += 1 + auxRecordsOf(x, s);
    }
  for (int x = 0; x < 2; ++x)
    for (uint32_t s = 0; s < in[x].symbols.size(); ++s)
    {
      const Symbol& symbol = in[x].symbols[s];
      if (symbol.isAux || newSymbol[x][s] != NONE)
        continue;
      if (x == 1 && s == featuresAt[1] && featuresAt[0] != NONE)
        newSymbol[x][s] = newSymbol[0][featuresAt[0]];
      else if (!isExternal(x, s))
        continue;
      else if (auto local = localByName[1 - x].find(symbol.name); kindOf(x, s) == Kind::Undefined && local != localByName[1 - x].end())
        newSymbol[x][s] = newSymbol[1 - x][local->second];
      else if (auto at = chosen.find(symbol.name); at != chosen.end())
        newSymbol[x][s] = newSymbol[at->second.x][at->second.s];
    }

  // The string table: names of more than 8 characters.
  std::string strings(4, '\0');
  std::unordered_map<std::string_view, uint32_t> stringAt;
  auto addString = [&](std::string_view name) -> uint32_t
  {
    auto [at, added] = stringAt.emplace(name, uint32_t(strings.size()));
    if (added)
    {
      strings.append(name);
      strings.push_back('\0');
    }
    return at->second;
  };

  // The merged object's bytes: its header, the section headers, each section's data and relocations, the symbol table and
  // the string table.
  const size_t headerSize = big ? BIG_HEADER : PLAIN_HEADER;
  merged.assign(headerSize + order.size() * SECTION_HEADER, '\0');
  std::vector<std::string_view> dataOf(order.size());
  std::vector<uint32_t> relocationsAt(order.size()), dataAt(order.size());
  for (size_t k = 0; k < order.size(); ++k)
  {
    auto [x, i] = order[k];
    const Section& section = in[x].sections[i];
    std::string_view data = x == directivesIn && i == directivesAt ? std::string_view(directives) : section.data;
    if (auto anew = rewritten.find(key(x, i)); anew != rewritten.end())
      data = anew->second;
    dataOf[k] = data;
    if (!data.empty())
    {
      merged.resize((merged.size() + 3) & ~size_t(3));
      dataAt[k] = uint32_t(merged.size());
      merged.append(data);
    }
    if (section.relocations.empty())
      continue;
    relocationsAt[k] = uint32_t(merged.size());
    if (section.relocations.size() >= 0xffff) // (the count in the first's address)
    {
      append32(merged, uint32_t(section.relocations.size() + 1));
      append32(merged, 0);
      append16(merged, 0);
    }
    for (const Relocation& relocation : section.relocations)
    {
      uint32_t symbol = newSymbol[x][relocation.symbol];
      if (symbol == NONE)
        return error = std::string(x ? "the second" : "the first") + " object's section " + std::string(section.name) +
                       " has a relocation of a symbol left out (" + std::string(in[x].symbols[relocation.symbol].name) + ")", false;
      append32(merged, relocation.address);
      append32(merged, symbol);
      append16(merged, relocation.type);
    }
  }
  if (merged.size() > 0xffffffffu)
    return error = "the merged object would be 4 GB or more", false;
  for (size_t k = 0; k < order.size(); ++k)
  {
    auto [x, i] = order[k];
    const Section& section = in[x].sections[i];
    char header[SECTION_HEADER] = {};
    if (section.name.size() <= 8)
      memcpy(header, section.name.data(), section.name.size());
    else
    {
      uint32_t offset = addString(section.name);
      std::string field;
      if (offset <= 9999999)
        field = "/" + std::to_string(offset);
      else
      {
        static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        field = "//";
        for (int d = 5; d >= 0; --d)
          field += digits[(uint64_t(offset) >> (6 * d)) & 63];
      }
      memcpy(header, field.data(), field.size());
    }
    uint32_t rawSize = section.characteristics & SCN_CNT_UNINITIALIZED_DATA ? section.rawSize : uint32_t(dataOf[k].size());
    bool overflow = section.relocations.size() >= 0xffff;
    uint32_t characteristics = overflow ? section.characteristics | SCN_LNK_NRELOC_OVFL : section.characteristics & ~SCN_LNK_NRELOC_OVFL;
    uint16_t relocationCount = overflow ? 0xffff : uint16_t(section.relocations.size());
    memcpy(header + 8, &section.virtualSize, 4);
    memcpy(header + 12, &section.virtualAddress, 4);
    memcpy(header + 16, &rawSize, 4);
    memcpy(header + 20, &dataAt[k], 4);
    memcpy(header + 24, &relocationsAt[k], 4);
    memcpy(header + 32, &relocationCount, 2);
    memcpy(header + 36, &characteristics, 4);
    memcpy(merged.data() + headerSize + k * SECTION_HEADER, header, SECTION_HEADER);
  }

  // The symbol table.
  const size_t symbolTable = merged.size();
  for (const Written& w : written)
  {
    const Input& from = in[w.x];
    const Symbol& symbol = from.symbols[w.s];
    char record[20] = {};
    if (symbol.name.size() <= 8)
      memcpy(record, symbol.name.data(), symbol.name.size());
    else
    {
      uint32_t offset = addString(symbol.name);
      memcpy(record + 4, &offset, 4);
    }
    memcpy(record + 8, &symbol.value, 4);
    int32_t section = symbol.section > 0 ? int32_t(newSection[w.x][size_t(symbol.section - 1)]) : symbol.section;
    uint32_t auxCount = auxRecordsOf(w.x, w.s);
    if (auxCount > 255)
      return error = "the file name of " + from.which + " is too long for its symbol", false;
    if (big)
    {
      memcpy(record + 12, &section, 4);
      memcpy(record + 16, &symbol.type, 2);
      record[18] = char(symbol.storageClass);
      record[19] = char(auxCount);
    }
    else
    {
      int16_t plain = int16_t(section);
      memcpy(record + 12, &plain, 2);
      memcpy(record + 14, &symbol.type, 2);
      record[16] = char(symbol.storageClass);
      record[17] = char(auxCount);
    }
    merged.append(record, recordSize);
    if (symbol.storageClass == CLASS_FILE)
    {
      std::string name(symbol.aux.data(), strnlen(symbol.aux.data(), symbol.aux.size()));
      name.resize(size_t(auxCount) * recordSize, '\0');
      merged.append(name);
    }
    else if (symbol.storageClass == CLASS_WEAK_EXTERNAL)
    {
      uint32_t tag = newSymbol[w.x][read32(symbol.aux, 0)];
      if (tag == NONE)
        return error = from.which + "'s weak external " + std::string(symbol.name) + " has its default left out", false;
      char aux[20] = {};
      memcpy(aux, &tag, 4);
      memcpy(aux + 4, symbol.aux.data() + 4, 4);
      merged.append(aux, recordSize);
    }
    else if (from.isSectionDefinition(w.s))
    {
      const Section& defined = from.sections[size_t(symbol.section - 1)];
      uint32_t length = defined.length, sum = defined.checksum;
      uint16_t relocationCount = defined.relocationCount;
      if (w.x == directivesIn && uint32_t(symbol.section - 1) == directivesAt && directives.size() != defined.data.size())
      {
        length = uint32_t(directives.size());
        sum = checksum(directives);
      }
      if (auto anew = rewritten.find(key(w.x, uint32_t(symbol.section - 1))); anew != rewritten.end())
      {
        length = uint32_t(anew->second.size());
        sum = checksum(anew->second);
      }
      uint32_t associated = defined.selection == SELECT_ASSOCIATIVE ? newSection[w.x][defined.associated - 1] : defined.associated;
      if (defined.selection == SELECT_ASSOCIATIVE && associated == 0)
        return error = from.which + "'s section " + std::string(defined.name) + " is associative to a section left out", false;
      if (!big && associated > 0xffff)
        return error = "section " + std::string(defined.name) + "'s association does not fit the plain form", false;
      char aux[20] = {};
      memcpy(aux, &length, 4);
      memcpy(aux + 4, &relocationCount, 2);
      memcpy(aux + 6, &defined.lineCount, 2);
      memcpy(aux + 8, &sum, 4);
      uint16_t low = uint16_t(associated), high = uint16_t(associated >> 16);
      memcpy(aux + 12, &low, 2);
      aux[14] = char(defined.selection);
      if (big)
        memcpy(aux + 16, &high, 2);
      merged.append(aux, recordSize);
    }
    else if (symbol.auxCount != 0)
      return error = from.which + "'s symbol " + std::string(symbol.name) + " has auxiliary records the merge does not know", false;
  }
  uint32_t stringsSize = uint32_t(strings.size());
  memcpy(strings.data(), &stringsSize, 4);
  merged.append(strings);
  if (merged.size() > 0xffffffffu)
    return error = "the merged object would be 4 GB or more", false;

  // The header.
  std::string header;
  if (big)
  {
    append16(header, 0);
    append16(header, 0xffff);
    append16(header, 2);
    append16(header, in[0].machine);
    append32(header, in[0].timestamp);
    header.append(reinterpret_cast<const char*>(BIG_OBJECT_CLASS), 16);
    append32(header, 0); // (SizeOfData, Flags, MetaDataSize, MetaDataOffset)
    append32(header, 0);
    append32(header, 0);
    append32(header, 0);
    append32(header, uint32_t(order.size()));
    append32(header, uint32_t(symbolTable));
    append32(header, records);
  }
  else
  {
    append16(header, in[0].machine);
    append16(header, uint16_t(order.size()));
    append32(header, in[0].timestamp);
    append32(header, uint32_t(symbolTable));
    append32(header, records);
    append16(header, 0);
    append16(header, in[0].big ? in[1].characteristics : in[0].characteristics);
  }
  memcpy(merged.data(), header.data(), header.size());
  return true;
}
