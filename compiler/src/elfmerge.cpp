// Two ELF relocatable objects of one module made into one (elfmerge.hpp).
#include "elfmerge.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <utility>
#include <vector>

namespace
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
  constexpr uint64_t SHF_ALLOC = 0x2, SHF_INFO_LINK = 0x40, SHF_LINK_ORDER = 0x80, SHF_GROUP = 0x200;
  constexpr uint32_t SHN_UNDEF = 0, SHN_LORESERVE = 0xff00, SHN_XINDEX = 0xffff;
  constexpr unsigned char STB_GLOBAL = 1, STB_WEAK = 2, STT_NOTYPE = 0, STT_SECTION = 3, STT_FILE = 4;
  constexpr uint32_t GRP_COMDAT = 1;
  // A global index in a symbol map, before the merged object's number of local symbols is known.
  constexpr uint32_t GLOBAL = 0x80000000u;

  unsigned char bindingOf(const Symbol& symbol) { return symbol.info >> 4; }
  unsigned char typeOf(const Symbol& symbol) { return symbol.info & 0xf; }

  // How much a visibility constrains (ELF's rule: two references, the more constraining): default, protected, hidden,
  // internal.
  int constraint(unsigned char other)
  {
    static const int rank[4] = {0, 3, 2, 1};
    return rank[other & 3];
  }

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

  bool read(std::string_view bytes, Input& in, const std::string& which, std::string& error)
  {
    in.bytes = bytes;
    if (bytes.size() < sizeof(Header) || memcmp(bytes.data(), "\x7f" "ELF", 4) != 0)
      return error = which + " is not an ELF object", false;
    memcpy(&in.header, bytes.data(), sizeof(Header));
    if (in.header.ident[4] != 2 || in.header.ident[5] != 1 || in.header.type != 1)
      return error = which + " is not a 64-bit little-endian relocatable object", false;
    std::vector<SectionHeader> first;
    if (!readArray(bytes, in.header.sectionHeaders, 1, first))
      return error = which + "'s section headers are outside it", false;
    uint64_t count = in.header.sectionCount ? in.header.sectionCount : first[0].size;
    if (!readArray(bytes, in.header.sectionHeaders, count, in.sections))
      return error = which + "'s section headers are outside it", false;
    in.sectionNames = in.header.sectionNames == SHN_XINDEX ? first[0].link : in.header.sectionNames;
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
  std::vector<uint32_t> words(std::string_view data)
  {
    std::vector<uint32_t> out(data.size() / 4);
    if (!out.empty())
      memcpy(out.data(), data.data(), out.size() * 4);
    return out;
  }

  // A group of the merged object: its sections are those of one group of each object at most (a COMDAT group of the
  // same signature).
  struct Group
  {
    uint32_t flags = 0;
    int input = 0;            // the object whose signature symbol it keeps
    uint32_t signature = 0;   // that symbol, by its index there
    std::vector<std::pair<int, uint32_t>> members;
  };
}

bool mergeElfObjects(std::string_view first, std::string_view second, const std::unordered_set<std::string_view>& localNames,
                     std::string& merged, std::string& error)
{
  Input in[2];
  if (!read(first, in[0], "the first object", error) || !read(second, in[1], "the second object", error))
    return false;
  if (in[0].header.machine != in[1].header.machine)
    return error = "the two objects are of two machines", false;

  // The groups: a COMDAT group the second object has under a signature the first has too is the first's, its sections
  // added, unless the second's defines a symbol the first defines (the same group twice, as each back end writes the
  // personality routine's DW.ref): then the second's sections are left out.
  std::vector<char> dropped[2] = {std::vector<char>(in[0].sections.size()), std::vector<char>(in[1].sections.size())};
  std::vector<char> grouped[2] = {std::vector<char>(in[0].sections.size()), std::vector<char>(in[1].sections.size())};
  std::vector<Group> groups;
  std::unordered_map<std::string_view, size_t> comdats;
  // The global symbols each section of an object defines (made the first time a signature is in both).
  std::vector<std::vector<uint32_t>> globalsBySection[2];
  auto globalsIn = [&](int x, uint32_t section) -> const std::vector<uint32_t>&
  {
    static const std::vector<uint32_t> none;
    if (globalsBySection[x].empty())
    {
      globalsBySection[x].resize(in[x].sections.size());
      for (uint32_t s = in[x].firstGlobal; s < in[x].symbols.size(); ++s)
        if (in[x].symbolSections[s])
          globalsBySection[x][in[x].symbolSections[s]].push_back(s);
    }
    return section < globalsBySection[x].size() ? globalsBySection[x][section] : none;
  };
  for (int x = 0; x < 2; ++x)
    for (uint32_t i = 1; i < in[x].sections.size(); ++i)
    {
      if (in[x].sections[i].type != SHT_GROUP)
        continue;
      std::vector<uint32_t> content = words(in[x].data(i));
      uint32_t signature = in[x].sections[i].info;
      if (content.empty() || signature >= in[x].symbols.size())
        return error = "a group of the " + std::string(x ? "second" : "first") + " object is broken", false;
      for (size_t k = 1; k < content.size(); ++k)
        if (content[k] < grouped[x].size())
          grouped[x][content[k]] = 1;
      std::string_view name = in[x].symbolName(signature);
      auto known = content[0] & GRP_COMDAT ? comdats.find(name) : comdats.end();
      if (known == comdats.end())
      {
        if (content[0] & GRP_COMDAT)
          comdats.emplace(name, groups.size());
        Group& group = groups.emplace_back();
        group.flags = content[0];
        group.input = x;
        group.signature = signature;
        for (size_t k = 1; k < content.size(); ++k)
          group.members.emplace_back(x, content[k]);
        continue;
      }
      Group& group = groups[known->second];
      bool same = false;
      if (group.input != x)
      {
        std::unordered_set<std::string_view> defined;
        for (auto [y, member] : group.members)
          if (y != x)
            for (uint32_t s : globalsIn(y, member))
              defined.insert(in[y].symbolName(s));
        for (size_t k = 1; k < content.size() && !same; ++k)
          for (uint32_t s : globalsIn(x, content[k]))
            same = same || defined.count(in[x].symbolName(s));
      }
      if (same)
      {
        dropped[x][i] = 1;
        for (size_t k = 1; k < content.size(); ++k)
          if (content[k] < dropped[x].size())
            dropped[x][content[k]] = 1;
        continue;
      }
      dropped[x][i] = 1; // (its sections join the first's group)
      for (size_t k = 1; k < content.size(); ++k)
        group.members.emplace_back(x, content[k]);
    }

  // The merged object's sections: its groups, then each object's sections (each followed by its relocations), then the
  // symbol table, its names and the section names.
  auto keeps = [&](int x, uint32_t i)
  {
    const SectionHeader& section = in[x].sections[i];
    if (dropped[x][i])
      return false;
    switch (section.type)
    {
    case 0:
    case SHT_SYMTAB:
    case SHT_SYMTAB_SHNDX:
    case SHT_LLVM_ADDRSIG:
    case SHT_GROUP:
    case SHT_RELA:
      return false;
    case SHT_STRTAB:
      return i != in[x].sectionNames && i != in[x].sections[in[x].symbolTable].link;
    default:
      return true;
    }
  };
  // The second object's debug sections (DWARF's, outside groups) join the first's of the same name, after its bytes, as
  // a link joins them: a DWARF reader of an object reads one section of each name (llvm-dwarfdump --verify of two read
  // the second's tables for the first's units).
  auto joinable = [&](int x, uint32_t i)
  {
    const SectionHeader& section = in[x].sections[i];
    return keeps(x, i) && !grouped[x][i] && section.type == SHT_PROGBITS && !(section.flags & (SHF_ALLOC | SHF_GROUP)) &&
           in[x].sectionName(i).starts_with(".debug_");
  };
  std::unordered_map<std::string_view, uint32_t> debugSections;
  for (uint32_t i = 1; i < in[0].sections.size(); ++i)
    if (joinable(0, i))
      debugSections.emplace(in[0].sectionName(i), i);
  std::vector<uint32_t> joinedTo(in[1].sections.size());   // the first's section a section of the second joins (0: none)
  std::vector<uint64_t> joinedAt(in[1].sections.size());   // and where its bytes start there
  std::vector<std::vector<uint32_t>> joining(in[0].sections.size()); // the second's sections joining each of the first's
  std::vector<SectionHeader> joinedHeaders = in[0].sections;           // the first's sections with the bytes joined
  for (uint32_t i = 1; i < in[1].sections.size(); ++i)
  {
    if (!joinable(1, i))
      continue;
    auto to = debugSections.find(in[1].sectionName(i));
    if (to == debugSections.end())
      continue;
    const SectionHeader& section = in[1].sections[i];
    SectionHeader& target = joinedHeaders[to->second];
    if (section.flags != target.flags || section.entrySize != target.entrySize)
      continue;
    uint64_t alignment = section.alignment ? section.alignment : 1;
    joinedTo[i] = to->second;
    joinedAt[i] = (target.size + alignment - 1) / alignment * alignment;
    target.size = joinedAt[i] + section.size;
    target.alignment = std::max(target.alignment, alignment);
    joining[to->second].push_back(i);
  }
  // The first's sections' relocation sections in the merged object, a joining section's relocations among them (0: none).
  std::vector<uint32_t> joinedRelocations(in[0].sections.size());
  std::vector<uint32_t> newIndex[2] = {std::vector<uint32_t>(in[0].sections.size()), std::vector<uint32_t>(in[1].sections.size())};
  uint32_t count = 1 + uint32_t(groups.size());
  for (int x = 0; x < 2; ++x)
    for (uint32_t i = 1; i < in[x].sections.size(); ++i)
      if (x == 1 && joinedTo[i])
        newIndex[1][i] = newIndex[0][joinedTo[i]];
      else if (keeps(x, i))
      {
        newIndex[x][i] = count++;
        bool relocated = in[x].relocationsOf[i] != 0;
        if (x == 0)
          for (uint32_t joined : joining[i])
            relocated = relocated || in[1].relocationsOf[joined] != 0;
        if (!relocated)
          continue;
        if (in[x].relocationsOf[i])
          newIndex[x][in[x].relocationsOf[i]] = count;
        if (x == 0)
          joinedRelocations[i] = count;
        ++count;
      }
  // Where a symbol's section is a joined one of the second, its offset there.
  auto shiftOf = [&](int x, uint32_t s) -> uint64_t
  {
    uint32_t section = in[x].symbolSections[s];
    return x == 1 && section ? joinedAt[section] : 0;
  };
  const uint32_t symbolTableIndex = count++, symbolNamesIndex = count++, sectionNamesIndex = count++;
  const bool extended = count + 1 >= SHN_LORESERVE;
  const uint32_t extendedIndex = extended ? count++ : 0;

  // The symbols: the objects' local ones, and then one global symbol per name.
  std::vector<Symbol> locals(1), globals;
  std::vector<uint32_t> localSections(1), globalSections;
  std::string symbolNames(1, '\0');
  auto addName = [&](std::string_view name) -> uint32_t
  {
    if (name.empty())
      return 0;
    uint32_t at = uint32_t(symbolNames.size());
    symbolNames.append(name);
    symbolNames.push_back('\0');
    return at;
  };
  // A symbol's section in the merged object (0 for an undefined, absolute or common one, which keeps its own index); gone:
  // its section is left out.
  auto sectionOf = [&](int x, uint32_t s, bool& gone) -> uint32_t
  {
    uint32_t section = in[x].symbolSections[s];
    gone = section != 0 && newIndex[x][section] == 0;
    return section ? newIndex[x][section] : 0;
  };
  std::vector<uint32_t> symbolMap[2] = {std::vector<uint32_t>(in[0].symbols.size()), std::vector<uint32_t>(in[1].symbols.size())};
  std::unordered_map<std::string_view, uint32_t> localByName[2];
  for (int x = 0; x < 2; ++x)
    for (uint32_t s = 1; s < in[x].firstGlobal; ++s)
    {
      const Symbol& symbol = in[x].symbols[s];
      bool gone;
      uint32_t section = sectionOf(x, s, gone);
      if (gone)
        continue;
      Symbol out = symbol;
      std::string_view name = in[x].symbolName(s);
      out.name = typeOf(symbol) == STT_SECTION ? 0 : addName(name);
      if (typeOf(symbol) != STT_SECTION)
        out.value += shiftOf(x, s);
      symbolMap[x][s] = uint32_t(locals.size());
      if (typeOf(symbol) != STT_SECTION && typeOf(symbol) != STT_FILE && in[x].defined(s) && localNames.count(name))
        localByName[x].emplace(name, s);
      locals.push_back(out);
      localSections.push_back(section);
    }
  struct Global
  {
    bool defined = false;
    bool strong = false;
  };
  std::vector<Global> globalStates;
  std::unordered_map<std::string_view, uint32_t> globalByName;
  for (int x = 0; x < 2; ++x)
    for (uint32_t s = in[x].firstGlobal; s < in[x].symbols.size(); ++s)
    {
      const Symbol& symbol = in[x].symbols[s];
      std::string_view name = in[x].symbolName(s);
      bool gone;
      uint32_t section = sectionOf(x, s, gone);
      bool defines = in[x].defined(s) && !gone; // (a definition in a group left out names the first's)
      if (!defines)
        if (auto local = localByName[1 - x].find(name); local != localByName[1 - x].end())
        {
          symbolMap[x][s] = symbolMap[1 - x][local->second];
          continue;
        }
      auto [at, added] = globalByName.emplace(name, uint32_t(globals.size()));
      if (added)
      {
        Symbol out = symbol;
        out.name = addName(name);
        if (defines)
          out.value += shiftOf(x, s);
        globals.push_back(out);
        globalSections.push_back(defines ? section : 0);
        if (!defines)
          globals.back().section = SHN_UNDEF;
        globalStates.push_back({defines, bindingOf(symbol) == STB_GLOBAL});
      }
      else
      {
        Symbol& out = globals[at->second];
        Global& state = globalStates[at->second];
        unsigned char other = constraint(symbol.other) > constraint(out.other) ? symbol.other : out.other;
        if (defines && state.defined)
          return error = "both objects define " + std::string(name), false;
        if (defines)
        {
          uint32_t keptName = out.name;
          out = symbol;
          out.name = keptName;
          out.value += shiftOf(x, s);
          globalSections[at->second] = section;
          state.defined = true;
        }
        else if (!state.defined)
        {
          state.strong = state.strong || bindingOf(symbol) == STB_GLOBAL;
          out.info = (unsigned char)(((state.strong ? STB_GLOBAL : STB_WEAK) << 4) | (typeOf(out) == STT_NOTYPE ? typeOf(symbol) : typeOf(out)));
        }
        out.other = (unsigned char)((out.other & ~3) | (other & 3));
      }
      symbolMap[x][s] = GLOBAL | at->second;
    }
  const uint32_t localCount = uint32_t(locals.size());
  auto finalSymbol = [&](int x, uint32_t s) -> uint32_t
  {
    uint32_t mapped = symbolMap[x][s];
    return mapped & GLOBAL ? localCount + (mapped & ~GLOBAL) : mapped;
  };

  // The merged object's bytes: its header, the sections in order, the section headers.
  std::vector<SectionHeader> headers(count);
  std::string sectionNames(1, '\0');
  std::unordered_map<std::string_view, uint32_t> sectionNameAt;
  auto addSectionName = [&](std::string_view name) -> uint32_t
  {
    auto [at, added] = sectionNameAt.emplace(name, uint32_t(sectionNames.size()));
    if (added)
    {
      sectionNames.append(name);
      sectionNames.push_back('\0');
    }
    return at->second;
  };
  merged.assign(sizeof(Header), '\0');
  auto place = [&](uint32_t index, SectionHeader header, std::string_view bytes)
  {
    uint64_t alignment = header.alignment ? header.alignment : 1;
    merged.resize(size_t((merged.size() + alignment - 1) / alignment * alignment));
    header.offset = merged.size();
    header.address = 0;
    if (header.type != SHT_NOBITS)
      merged.append(bytes);
    headers[index] = header;
  };
  for (size_t g = 0; g < groups.size(); ++g)
  {
    const Group& group = groups[g];
    std::vector<uint32_t> content{group.flags};
    std::unordered_set<uint32_t> listed;
    auto add = [&](int x, uint32_t i)
    {
      if (i < newIndex[x].size() && newIndex[x][i] && listed.insert(newIndex[x][i]).second)
        content.push_back(newIndex[x][i]);
    };
    for (auto [x, member] : group.members)
    {
      add(x, member);
      if (member < in[x].relocationsOf.size())
        add(x, in[x].relocationsOf[member]);
    }
    uint32_t signature = finalSymbol(group.input, group.signature);
    if (!signature)
      return error = "a group's signature symbol is left out (" + std::string(in[group.input].symbolName(group.signature)) + ")", false;
    SectionHeader header{};
    header.name = addSectionName(".group");
    header.type = SHT_GROUP;
    header.link = symbolTableIndex;
    header.info = signature;
    header.alignment = 4;
    header.entrySize = 4;
    header.size = content.size() * 4;
    place(uint32_t(1 + g), header, std::string_view(reinterpret_cast<const char*>(content.data()), content.size() * 4));
  }
  // The relocations of section i of object x, for the merged object: their symbols its, their offsets moved by shift (the
  // section's place in a joined one); one naming the section symbol of a joined section of the second adds its place.
  std::vector<Relocation> relocations;
  auto addRelocations = [&](int x, uint32_t i, uint64_t shift) -> bool
  {
    std::string_view name = in[x].sectionName(i);
    uint32_t r = in[x].relocationsOf[i];
    if (!r)
      return true;
    size_t start = relocations.size();
    std::vector<Relocation> read;
    if (!readArray(in[x].bytes, in[x].sections[r].offset, in[x].sections[r].size / sizeof(Relocation), read))
      return error = "the relocations of " + std::string(name) + " are broken", false;
    relocations.insert(relocations.end(), read.begin(), read.end());
    for (size_t k = start; k < relocations.size(); ++k)
    {
      Relocation& relocation = relocations[k];
      uint32_t symbol = uint32_t(relocation.info >> 32);
      if (symbol >= in[x].symbols.size())
        return error = "a relocation of " + std::string(name) + " names no symbol", false;
      uint32_t mapped = symbol ? finalSymbol(x, symbol) : 0;
      if (symbol && !mapped)
        return error = "a relocation of " + std::string(name) + " names a symbol left out (" + std::string(in[x].symbolName(symbol)) + ")", false;
      relocation.info = (uint64_t(mapped) << 32) | (relocation.info & 0xffffffffu);
      relocation.offset += shift;
      if (symbol && typeOf(in[x].symbols[symbol]) == STT_SECTION)
        relocation.addend += int64_t(shiftOf(x, symbol));
    }
    return true;
  };
  for (int x = 0; x < 2; ++x)
    for (uint32_t i = 1; i < in[x].sections.size(); ++i)
    {
      if (!keeps(x, i) || (x == 1 && joinedTo[i]))
        continue;
      SectionHeader header = x == 0 ? joinedHeaders[i] : in[x].sections[i];
      std::string_view name = in[x].sectionName(i);
      header.name = addSectionName(name);
      if (header.flags & SHF_LINK_ORDER)
        header.link = header.link < newIndex[x].size() ? newIndex[x][header.link] : 0;
      else if (header.link)
        return error = "section " + std::string(name) + " links to another section, which the merge does not know", false;
      if ((header.flags & SHF_INFO_LINK) && header.info)
        header.info = header.info < newIndex[x].size() ? newIndex[x][header.info] : 0;
      relocations.clear();
      if (!addRelocations(x, i, 0))
        return false;
      // The relocation section whose header the merged one's copies: the section's own, or a joining one's.
      int rx = x;
      uint32_t r = in[x].relocationsOf[i], relocationIndex = x == 0 ? joinedRelocations[i] : r ? newIndex[x][r] : 0;
      if (x == 0 && !joining[i].empty())
      {
        std::string bytes(in[x].data(i));
        for (uint32_t joined : joining[i])
        {
          bytes.resize(size_t(joinedAt[joined]), '\0');
          bytes.append(in[1].data(joined));
          if (!addRelocations(1, joined, joinedAt[joined]))
            return false;
          if (!r && in[1].relocationsOf[joined])
          {
            rx = 1;
            r = in[1].relocationsOf[joined];
          }
        }
        place(newIndex[x][i], header, bytes);
      }
      else
        place(newIndex[x][i], header, in[x].data(i));
      if (!relocationIndex)
        continue;
      SectionHeader relocationHeader = in[rx].sections[r];
      relocationHeader.name = addSectionName(in[rx].sectionName(r));
      relocationHeader.link = symbolTableIndex;
      relocationHeader.info = newIndex[x][i];
      relocationHeader.size = relocations.size() * sizeof(Relocation);
      place(relocationIndex, relocationHeader,
            std::string_view(reinterpret_cast<const char*>(relocations.data()), relocations.size() * sizeof(Relocation)));
    }

  // The symbol table (local symbols first), with the extended section indices where there are that many sections.
  std::vector<Symbol> symbols = std::move(locals);
  symbols.insert(symbols.end(), globals.begin(), globals.end());
  std::vector<uint32_t> sections = std::move(localSections);
  sections.insert(sections.end(), globalSections.begin(), globalSections.end());
  std::vector<uint32_t> extendedIndices(extended ? symbols.size() : 0);
  for (size_t s = 1; s < symbols.size(); ++s)
  {
    uint32_t section = sections[s];
    if (section == 0)
      continue; // (undefined, absolute or common, as it was)
    if (section >= SHN_LORESERVE)
    {
      symbols[s].section = uint16_t(SHN_XINDEX);
      extendedIndices[s] = section;
    }
    else
      symbols[s].section = uint16_t(section);
  }
  SectionHeader symbolTable{};
  symbolTable.name = addSectionName(".symtab");
  symbolTable.type = SHT_SYMTAB;
  symbolTable.link = symbolNamesIndex;
  symbolTable.info = localCount;
  symbolTable.alignment = 8;
  symbolTable.entrySize = sizeof(Symbol);
  symbolTable.size = symbols.size() * sizeof(Symbol);
  place(symbolTableIndex, symbolTable, std::string_view(reinterpret_cast<const char*>(symbols.data()), symbols.size() * sizeof(Symbol)));
  SectionHeader names{};
  names.name = addSectionName(".strtab");
  names.type = SHT_STRTAB;
  names.alignment = 1;
  names.size = symbolNames.size();
  place(symbolNamesIndex, names, symbolNames);
  if (extended)
  {
    SectionHeader indices{};
    indices.name = addSectionName(".symtab_shndx");
    indices.type = SHT_SYMTAB_SHNDX;
    indices.link = symbolTableIndex;
    indices.alignment = 4;
    indices.entrySize = 4;
    indices.size = extendedIndices.size() * 4;
    place(extendedIndex, indices, std::string_view(reinterpret_cast<const char*>(extendedIndices.data()), extendedIndices.size() * 4));
  }
  SectionHeader sectionNameTable{};
  sectionNameTable.name = addSectionName(".shstrtab");
  sectionNameTable.type = SHT_STRTAB;
  sectionNameTable.alignment = 1;
  sectionNameTable.size = sectionNames.size();
  place(sectionNamesIndex, sectionNameTable, sectionNames);

  merged.resize((merged.size() + 7) / 8 * 8);
  Header header = in[0].header;
  header.sectionHeaders = merged.size();
  header.sectionHeaderSize = sizeof(SectionHeader);
  header.sectionCount = count < SHN_LORESERVE ? uint16_t(count) : 0;
  header.sectionNames = sectionNamesIndex < SHN_LORESERVE ? uint16_t(sectionNamesIndex) : uint16_t(SHN_XINDEX);
  headers[0] = SectionHeader{};
  if (count >= SHN_LORESERVE)
    headers[0].size = count;
  if (sectionNamesIndex >= SHN_LORESERVE)
    headers[0].link = sectionNamesIndex;
  memcpy(merged.data(), &header, sizeof(Header));
  merged.append(reinterpret_cast<const char*>(headers.data()), headers.size() * sizeof(SectionHeader));
  return true;
}
