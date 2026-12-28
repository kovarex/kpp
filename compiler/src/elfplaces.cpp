// An edited file's object laid out so that its next versions keep their places (elfplaces.hpp).
#include "elfplaces.hpp"

#include <algorithm>
#include <cstdio>
#include <deque>
#include <span>
#include <unordered_map>

#include "NameHash.hpp"

namespace
{
  using namespace elf;

  constexpr const char* kindSections[placedKinds] = {".text", ".rodata", ".data.rel.ro", ".data", ".bss", ".gcc_except_table"};

  uint64_t alignUp(uint64_t at, uint64_t alignment) { return (at + alignment - 1) / alignment * alignment; }

  template <class T>
  T readAt(std::string_view bytes, size_t at)
  {
    T value{};
    if (at <= bytes.size() && bytes.size() - at >= sizeof(T))
      memcpy(&value, bytes.data() + at, sizeof(T));
    return value;
  }

  template <class T>
  void writeAt(char* bytes, size_t at, T value)
  {
    memcpy(bytes + at, &value, sizeof(T));
  }

  // Writes one thing after another.
  struct Writer
  {
    char* at;

    template <class T>
    void add(T value)
    {
      memcpy(this->at, &value, sizeof(T));
      this->at += sizeof(T);
    }

    void add(const void* bytes, size_t size)
    {
      if (size)
        memcpy(this->at, bytes, size);
      this->at += size;
    }
  };

  // A section of the object that goes into the section of its kind.
  struct Item
  {
    uint32_t section;
    std::span<const std::string_view> names; // the function's or global's it holds; none where only the object itself refers to it
    uint64_t size;
    uint64_t alignment;
    uint64_t at = 0;
    // The places of the names of a function that has several. One of them, `at`, has the code, each other one a jump there: a function
    // that codegen folded with this one (its code the same) keeps a place of its own, for when it no longer is.
    std::vector<uint64_t> jumps;
  };
  constexpr uint64_t jumpRoom = 8; // (jmp rel32, five bytes)

  // A layout: what a placed object's section `placesSection` holds.
  struct Plan
  {
    Places places;
    std::vector<Slot> slots;
    std::string names;

    std::string_view name(const Slot& slot) const { return std::string_view(this->names).substr(slot.name, slot.nameSize); }

    void add(Kind kind, std::string_view name, uint64_t at, uint64_t room, uint64_t alignment)
    {
      this->slots.push_back({kind, uint32_t(this->names.size()), uint32_t(name.size()), uint32_t(alignment), at, room});
      this->names.append(name);
      this->places.slots = uint32_t(this->slots.size());
    }

    // The place of a global, under each of its names.
    void add(Kind kind, const Item& item, uint64_t at, uint64_t room)
    {
      for (size_t n = 0; n < item.names.size(); ++n)
        this->add(kind, item.names[n], at, room, n ? 0 : item.alignment);
    }

    // How many places for a function's code it has, each of which has an unwind record (one for a jump alone has none).
    uint32_t functions() const
    {
      return uint32_t(std::count_if(this->slots.begin(), this->slots.end(), [](const Slot& s) { return s.kind == Kind::Code && s.alignment; }));
    }

    size_t size() const { return sizeof(Places) + this->slots.size() * sizeof(Slot) + this->names.size(); }

    void write(Writer out) const
    {
      out.add(this->places);
      out.add(this->slots.data(), this->slots.size() * sizeof(Slot));
      out.add(this->names.data(), this->names.size());
    }

    bool read(std::string_view bytes)
    {
      if (bytes.size() < sizeof(Places))
        return false;
      memcpy(&this->places, bytes.data(), sizeof(Places));
      if (this->places.version != Places::current || !readArray(bytes, sizeof(Places), this->places.slots, this->slots))
        return false;
      this->names = bytes.substr(sizeof(Places) + this->slots.size() * sizeof(Slot));
      return std::all_of(this->slots.begin(), this->slots.end(), [&](const Slot& s)
      {
        return s.name <= this->names.size() && s.nameSize <= this->names.size() - s.name && uint32_t(s.kind) <= uint32_t(Kind::Routine);
      });
    }
  };

  // How a function is unwound (.eh_frame's FDE).
  struct Record
  {
    uint32_t code; // its section
    uint32_t range;
    std::string_view instructions;
    const Relocation* handlers = nullptr; // its table's address; none: it handles nothing
  };

  struct Object
  {
    Input in;
    std::vector<std::span<const Relocation>> relocations; // each section's, where they are in the object,
    std::deque<std::vector<Relocation>> copied;           // or here
    std::vector<std::string_view> names;                  // of the items, one after another
    std::vector<Item> items[placedKinds];
    std::vector<uint32_t> whole, debug; // the sections of the last two kinds
    std::vector<uint32_t> unwinding;    // .eh_frame's
    std::vector<Record> records;
    std::string entry; // .eh_frame's CIE, the record all of the object's have in common, its personality routine's address 0
    uint32_t personalityAt = 0; // where that is in it; 0: none
    const Relocation* personality = nullptr;
    size_t longest = 0; // of the records, without the bytes that pad them
    uint32_t pointers[placedKinds]{};
    uint64_t end[placedKinds]{};             // where the items of each kind end (placeItems)
    std::vector<uint64_t> unused[placedKinds]; // the places in each kind's section that have an address of no use (fits)
  };

  // The places of the addresses that the dynamic linker relocates in each kind's section of a placed object, in order, and where its slots end.
  struct Addresses
  {
    std::vector<uint64_t> places[placedKinds];
    uint64_t fixed[placedKinds]{};
  };

  constexpr uint32_t R_X86_64_64 = 1, R_X86_64_PC32 = 2, R_X86_64_32 = 10;
  uint32_t typeOf(const Relocation& r) { return uint32_t(r.info); }
  uint32_t symbolOf(const Relocation& r) { return uint32_t(r.info >> 32); }

  constexpr auto byOffset = [](const Relocation& a, const Relocation& b) { return a.offset < b.offset; };

  // Relocations in the order of what they relocate, as they are when they are in it (what TPDE writes is).
  std::span<const Relocation> sorted(Object& object, std::span<const Relocation> relocations)
  {
    if (std::is_sorted(relocations.begin(), relocations.end(), byOffset))
      return relocations;
    std::vector<Relocation>& copy = object.copied.emplace_back(relocations.begin(), relocations.end());
    std::sort(copy.begin(), copy.end(), byOffset);
    return copy;
  }

  // The records of .eh_frame's section i: each function's, and the entry (CIE) they have in common, taken into object.
  bool readUnwinding(Object& object, uint32_t i, std::string& why)
  {
    std::string_view bytes = object.in.data(i);
    const std::span<const Relocation> relocations = object.relocations[i] = sorted(object, object.relocations[i]);
    auto relocationAt = [&](size_t at) -> const Relocation*
    {
      auto found = std::lower_bound(relocations.begin(), relocations.end(), at, [](const Relocation& r, size_t offset) { return r.offset < offset; });
      return found != relocations.end() && found->offset == at ? &*found : nullptr;
    };
    auto trimmed = [](std::string_view instructions) // (without the nops that pad a record)
    {
      while (!instructions.empty() && instructions.back() == 0)
        instructions.remove_suffix(1);
      return instructions;
    };
    std::unordered_map<size_t, bool> entries; // each CIE of the section: whether its records name handlers
    for (size_t at = 0; at + 8 <= bytes.size();)
    {
      const uint32_t length = readAt<uint32_t>(bytes, at), id = readAt<uint32_t>(bytes, at + 4);
      if (length == 0)
        break;
      if (length < 8 || length > bytes.size() - at - 4)
        return why = ".eh_frame has a record that is not in it", false;
      std::string_view record = bytes.substr(at, 4 + size_t(length));
      if (id == 0)
      {
        // Version 1; "zR" or "zPLR"; an alignment of 1 for code and -8 for data; the return address's register; then the encodings:
        // the personality's an indirect address, all relative to where they are, in four bytes.
        const bool personality = record.substr(8).starts_with(std::string_view("\1zPLR\0\1\x78\x10\7\x9b", 11));
        const bool plain = record.substr(8).starts_with(std::string_view("\1zR\0\1\x78\x10\1\x1b", 9));
        const size_t instructions = personality ? 8 + 11 + 6 : 8 + 9;
        if (!(personality || plain) || record.size() < instructions || (personality && record.substr(8 + 11 + 4, 2) != "\x1b\x1b"))
          return why = ".eh_frame has a CIE of another form", false;
        entries.emplace(at, personality);
        std::string entry(8, '\0');
        entry += record.substr(8, instructions - 8);
        if (personality)
          writeAt<uint32_t>(entry.data(), 8 + 11, 0);
        entry += trimmed(record.substr(instructions));
        const Relocation* routine = personality ? relocationAt(at + 8 + 11) : nullptr;
        if (personality && (!routine || typeOf(*routine) != R_X86_64_PC32))
          return why = ".eh_frame's personality routine is not relocated", false;
        if (personality && !object.personality)
        {
          object.entry = entry;
          object.personalityAt = 8 + 11;
          object.personality = routine;
        }
        else if (object.entry.empty())
          object.entry = entry;
        else if (trimmed(std::string_view(entry).substr(instructions)) != trimmed(std::string_view(object.entry).substr(object.personality ? 8 + 11 + 6 : 8 + 9)))
          return why = ".eh_frame has CIEs with other instructions", false;
        else if (personality && object.in.symbolSections[symbolOf(*routine)] == 0 && symbolOf(*routine) != symbolOf(*object.personality))
          return why = ".eh_frame has two personality routines", false;
      }
      else
      {
        auto entry = entries.find(at + 4 - id);
        const Relocation* start = relocationAt(at + 8);
        if (entry == entries.end() || !start || typeOf(*start) != R_X86_64_PC32)
          return why = ".eh_frame has a record of another form", false;
        const uint32_t symbol = symbolOf(*start), code = object.in.symbolSections[symbol];
        if (!code || object.in.symbols[symbol].value + uint64_t(start->addend) != 0)
          return why = ".eh_frame has a record of no whole function", false;
        const size_t instructions = entry->second ? 21 : 17;
        if (record.size() < instructions || uint8_t(record[16]) != (entry->second ? 4 : 0))
          return why = ".eh_frame has a record of another form", false;
        Record& out = object.records.emplace_back();
        out.code = code;
        out.range = readAt<uint32_t>(record, 12);
        out.instructions = trimmed(record.substr(instructions));
        out.handlers = entry->second ? relocationAt(at + 17) : nullptr;
        object.longest = std::max(object.longest, 21 + out.instructions.size());
      }
      at += 4 + size_t(length);
    }
    return true;
  }

  // The debug sections that a placed object may have, and the room for one in an object that has none, for a file that will be edited: what
  // TPDE writes, which each object has, then what LLVM writes beside it for the functions of a module that are LLVM's (those with vector
  // values). Until 2026-12-29 an object with the latter had no places: every edit of a file with such a function took a whole link, and so
  // did the first one of each other file in its module.
  struct DebugSection
  {
    std::string_view name;
    uint64_t room;
  };
  constexpr DebugSection debugSections[] = {{".debug_info", 0}, {".debug_line", 0}, {".debug_rnglists", 0}, {".debug_abbrev", 0}, {".debug_addr", 0},
                                            {".debug_str_offsets", 4096}, {".debug_str", 16384}, {".debug_line_str", 2048}, {".debug_loclists", 2048}};

  // The object's sections by their kinds, and its unwinding; false where it has something of no kind.
  bool classify(Object& object, std::string& why)
  {
    Input& in = object.in;
    if (in.header.machine != 62)
      return why = "it is not for x86-64", false;
    const uint32_t count = uint32_t(in.sections.size());
    object.relocations.resize(count);
    for (uint32_t i = 1; i < count; ++i)
      if (const uint32_t r = in.relocationsOf[i])
      {
        // (read where they are, not copied, as they are aligned there: a clean build of the game places a quarter of a million sections)
        const SectionHeader& section = in.sections[r];
        const size_t size = size_t(section.size / sizeof(Relocation));
        const char* start = in.bytes.data() + section.offset;
        if (uintptr_t(start) % alignof(Relocation) == 0)
          object.relocations[i] = {reinterpret_cast<const Relocation*>(start), size};
        else
        {
          std::vector<Relocation>& copy = object.copied.emplace_back(size);
          memcpy(copy.data(), start, size * sizeof(Relocation));
          object.relocations[i] = copy;
        }
      }
    for (std::span<const Relocation> list : object.relocations)
      for (const Relocation& r : list)
        if (symbolOf(r) >= in.symbols.size())
          return why = "a relocation names no symbol", false;
    // What each section holds: its global symbols (a function's folded with it name the same place).
    std::vector<uint32_t> namesEnd(count + 1); // (where each section's names end in object.names: they start where the last one's end)
    std::vector<char> strong(count);
    for (uint32_t s = in.firstGlobal; s < in.symbols.size(); ++s)
      if (const uint32_t section = in.symbolSections[s])
      {
        if (in.symbols[s].value != 0 && (in.sections[section].flags & (SHF_ALLOC | SHF_TLS)) == SHF_ALLOC)
          return why = std::string(in.symbolName(s)) + " is inside a section", false;
        ++namesEnd[section + 1];
        strong[section] = char(strong[section] | (bindingOf(in.symbols[s]) == STB_GLOBAL));
      }
    for (uint32_t i = 1; i <= count; ++i)
      namesEnd[i] += namesEnd[i - 1];
    object.names.resize(namesEnd[count]);
    for (uint32_t s = in.firstGlobal; s < in.symbols.size(); ++s)
      if (const uint32_t section = in.symbolSections[s])
        object.names[namesEnd[section]++] = in.symbolName(s);
    auto namesOf = [&](uint32_t section) { return std::span<const std::string_view>(object.names).subspan(namesEnd[section - 1], namesEnd[section] - namesEnd[section - 1]); };
    for (uint32_t i = 1; i < count; ++i)
    {
      const SectionHeader& section = in.sections[i];
      std::string_view name = in.sectionName(i);
      switch (section.type)
      {
      case 0:
      case SHT_SYMTAB:
      case SHT_SYMTAB_SHNDX:
      case SHT_STRTAB:
      case SHT_LLVM_ADDRSIG:
      case SHT_RELA:
        continue;
      case SHT_GROUP: // (its weak symbols alone make its copies one, as TPDE's weak variables without a group are)
        for (uint32_t member : words(in.data(i)))
          if (member < count && strong[member])
            return why = "a group of it has a symbol that is not weak", false;
        continue;
      default:
        break;
      }
      if (section.flags & SHF_ALLOC)
      {
        Kind kind = Kind::Whole;
        if (name == ".eh_frame")
        {
          object.unwinding.push_back(i);
          continue;
        }
        if (section.flags & SHF_TLS)
          kind = Kind::Whole;
        else if (section.flags & SHF_EXECINSTR)
          kind = name.starts_with(".text") ? Kind::Code : Kind::Whole;
        else if (section.type == SHT_NOBITS)
          kind = Kind::Zeroed;
        else if (section.type != SHT_PROGBITS)
          kind = Kind::Whole;
        else if (name.starts_with(".gcc_except_table"))
          kind = Kind::Handlers;
        else if (section.flags & SHF_WRITE)
          kind = name.starts_with(".data.rel.ro") ? Kind::Relocated : name.starts_with(".data") ? Kind::Data : Kind::Whole;
        else if (name.starts_with(".rodata"))
          kind = Kind::Constants;
        if (kind == Kind::Whole)
        {
          object.whole.push_back(i);
          continue;
        }
        const size_t k = size_t(kind);
        const std::span<const std::string_view> names = namesOf(i);
        if (section.size == 0 && object.relocations[i].empty() && names.empty())
          continue; // (TPDE's .text beside the functions' own sections)
        if (kind == Kind::Code && names.empty())
          return why = "it has code of no name", false;
        object.items[k].push_back({i, names, section.size, std::max<uint64_t>(section.alignment, 1), 0, {}});
        for (const Relocation& r : object.relocations[i])
          object.pointers[k] += typeOf(r) == R_X86_64_64;
      }
      else if (name.starts_with(".debug_"))
      {
        if (name == ".debug_names") // (an index of LLVM's functions alone: a debugger reads the units that it does not have all the same)
          continue;
        if (std::none_of(std::begin(debugSections), std::end(debugSections), [&](const DebugSection& d) { return d.name == name; }))
          return why = "it has " + std::string(name), false;
        for (uint32_t other : object.debug)
          if (in.sectionName(other) == name)
            return why = "it has two " + std::string(name), false;
        object.debug.push_back(i);
      }
      else if (section.size)
        return why = "it has " + std::string(name), false;
    }
    for (uint32_t i : object.unwinding)
      if (!readUnwinding(object, i, why))
        return false;
    return true;
  }

  // What a debug section starts with that an object does not have while its places have room for it (the edited file has templates alone
  // now): a unit that says nothing, its length 0 here.
  std::string_view emptyUnit(std::string_view name)
  {
    // (a compilation unit without attributes, by the one abbreviation; the relocation of that table's address is its only one)
    if (name == ".debug_abbrev")
      return std::string_view("\1\21\0\0\0\0", 6);
    if (name == ".debug_info")
      return std::string_view("\0\0\0\0\5\0\1\10\0\0\0\0\1", 13);
    // (its header, 28 bytes from their number on: lines counted as in kpp's own units, a directory and a file without a name)
    if (name == ".debug_line")
      return std::string_view("\0\0\0\0\5\0\10\0\34\0\0\0\1\1\1\373\16\15\0\1\1\1\1\0\0\0\1\0\0\1\1\1\10\1\0\1\1\10\1\0", 40);
    if (name == ".debug_rnglists" || name == ".debug_loclists")
      return std::string_view("\0\0\0\0\5\0\10\0\0\0\0\0", 12);
    if (name == ".debug_addr")
      return std::string_view("\0\0\0\0\5\0\10\0", 8);
    if (name == ".debug_str_offsets")
      return std::string_view("\0\0\0\0\5\0\0\0", 8);
    return {};
  }

  // A debug section of `from` bytes padded to size, with zeros behind it: its last unit (or its last table) made longer by bytes that
  // say nothing.
  bool padDebug(std::string_view name, char* bytes, size_t from, size_t size)
  {
    if (from == size)
      return true;
    const bool units = name != ".debug_abbrev" && name != ".debug_str" && name != ".debug_line_str";
    if (from == 0)
    {
      const std::string_view empty = emptyUnit(name);
      if (size < empty.size())
        return false;
      memcpy(bytes, empty.data(), empty.size());
      if (units)
        writeAt<uint32_t>(bytes, 0, uint32_t(empty.size() - 4));
      from = empty.size();
    }
    if (!units) // (its last table, or name, ends before them)
      return size >= from;
    if (size < from || (size - from) % (name == ".debug_addr" ? 8 : name == ".debug_str_offsets" ? 4 : 1) != 0)
      return false;
    size_t last = 0;
    for (size_t at = 0; at + 4 <= from;)
    {
      const uint32_t length = readAt<uint32_t>({bytes, from}, at);
      if (length >= 0xfffffff0u || length > from - at - 4)
        return false;
      last = at;
      at += 4 + size_t(length);
      if (at + 4 > from && at != from)
        return false;
    }
    // (.debug_info: null entries after the unit's; .debug_rnglists, .debug_loclists: empty lists; .debug_addr, .debug_str_offsets: addresses
    // and names that nothing names; .debug_line: opcodes without an operand that write no row, and the end of a sequence without rows, in
    // file 0, as a table may have no other)
    if (name == ".debug_line")
    {
      memset(bytes + from, '\7', size - from);
      if (size - from >= 5)
        memcpy(bytes + size - 5, "\4\0\0\1\1", 5);
      else if (size - from >= 3)
        memcpy(bytes + size - 3, "\0\1\1", 3);
    }
    writeAt<uint32_t>(bytes, last, uint32_t(size - last - 4));
    return true;
  }

  // The room a function of size bytes gets: what an edit or two adds, in an object that edits change.
  uint64_t functionRoom(uint64_t size, ElfRoom room = ElfRoom::Edits)
  {
    return alignUp(size + (room == ElfRoom::Edits ? std::max<uint64_t>(96, size / 2) : 0), 16);
  }

  // The place of each of the object's items: the one its name has in the plan, else a new one behind the plan's others, with `room` for
  // more, which the plan has then; what has no name comes behind them all. False where one that must keep its place outgrew it.
  bool placeItems(Plan& plan, Object& object, ElfRoom room, std::string& why)
  {
    std::unordered_map<std::string_view, size_t, NameHash> slots[placedKinds]; // each name's, by its number
    const std::string names = plan.names;
    for (size_t i = 0; i < plan.slots.size(); ++i)
      if (const Slot& slot = plan.slots[i]; slot.nameSize && size_t(slot.kind) < placedKinds)
        slots[size_t(slot.kind)].emplace(std::string_view(names).substr(slot.name, slot.nameSize), i);
    for (size_t k = 0; k < placedKinds; ++k)
    {
      const Kind kind = Kind(k);
      uint64_t& end = plan.places.fixed[k];
      auto slotOf = [&](std::string_view name) -> Slot*
      {
        if (slots[k].empty())
          return nullptr;
        auto found = slots[k].find(name);
        return found == slots[k].end() ? nullptr : &plan.slots[found->second];
      };
      auto newSlot = [&](std::string_view name, uint64_t size, uint64_t alignment, uint64_t aligned)
      {
        const uint64_t at = alignUp(end, aligned);
        plan.add(kind, name, at, size, alignment);
        end = at + size;
        return at;
      };
      for (Item& item : object.items[k])
        if (item.names.empty())
          continue;
        else if (kind == Kind::Code)
        {
          // The code is at the first of its names' places that has room for it, or at a new one: what named the function finds a jump in
          // its old one (elfinplace.cpp).
          size_t body = 0;
          while (body < item.names.size())
            if (const Slot* slot = slotOf(item.names[body]); slot && slot->alignment && item.size <= slot->room && slot->at % item.alignment == 0)
              break;
            else
              ++body;
          if (body < item.names.size())
            item.at = slotOf(item.names[body])->at;
          else
          {
            body = 0;
            if (Slot* old = slotOf(item.names[0]))
              old->nameSize = 0;
            item.at = newSlot(item.names[0], functionRoom(item.size, room), item.alignment, std::max<uint64_t>(item.alignment, 16));
          }
          item.jumps.clear();
          if (item.names.size() > 1)
            item.jumps.assign(item.names.size(), item.at);
          for (size_t n = 0; n < item.names.size(); ++n)
            if (n != body)
            {
              const Slot* slot = slotOf(item.names[n]);
              item.jumps[n] = slot ? slot->at : newSlot(item.names[n], jumpRoom, 0, jumpRoom);
            }
        }
        else
        {
          const Slot* slot = nullptr;
          for (size_t n = 0; n < item.names.size() && !slot; ++n)
            slot = slotOf(item.names[n]);
          if (slot && (item.size > slot->room || slot->at % item.alignment))
            return why = std::string(item.names[0]) + " outgrew its place (" + std::to_string(item.size) + " bytes for " + std::to_string(slot->room) + ")", false;
          item.at = slot ? slot->at : newSlot(item.names[0], item.size, item.alignment, item.alignment);
          const uint64_t size = slot ? slot->room : item.size;
          for (size_t n = slot ? 0 : 1; n < item.names.size(); ++n)
            if (!slotOf(item.names[n]))
              plan.add(kind, item.names[n], item.at, size, 0);
        }
      object.end[k] = end;
      for (Item& item : object.items[k])
        if (item.names.empty())
        {
          item.at = alignUp(object.end[k], item.alignment);
          object.end[k] = item.at + item.size;
        }
    }
    return true;
  }

  // Whether the object, its items placed, is in the plan's sizes, and which places in it have an address of no use, so that it has as
  // many as the plan says. before: the addresses in each kind's section of the object the plan is of, in order, and where its named items end.
  bool fits(const Plan& plan, Object& object, const Addresses& before, std::string& why)
  {
    const Places& places = plan.places;
    for (size_t k = 0; k < placedKinds; ++k)
    {
      // Those of a global that the object has no more stay where they were, as an executable may go on having the global there
      // (elfinplace.cpp); the others are at the section's end.
      std::vector<std::pair<uint64_t, uint64_t>> used;
      if (!before.places[k].empty())
        for (const Item& item : object.items[k])
          used.emplace_back(item.at, item.at + item.size);
      std::sort(used.begin(), used.end());
      std::vector<uint64_t>& unused = object.unused[k];
      for (uint64_t at : before.places[k])
        if (at < before.fixed[k])
          if (auto after = std::upper_bound(used.begin(), used.end(), std::pair(at, ~uint64_t(0))); after == used.begin() || at >= (after - 1)->second)
            unused.push_back(at);
      const uint64_t have = object.pointers[k] + unused.size();
      if (have > places.pointers[k])
        return why = std::string(kindSections[k]) + " has more addresses than room for them", false;
      uint64_t end = object.end[k];
      if (const uint64_t more = places.pointers[k] - have)
      {
        for (uint64_t i = 1; i <= more; ++i)
          unused.push_back(places.size[k] - 8 * i);
        end = alignUp(end, 8) + 8 * more;
      }
      if (Kind(k) == Kind::Code) // (the spare records' functions, 16 bytes each at least)
        end = alignUp(end, 16) + 16 * (places.records - std::min(places.records, plan.functions()));
      if (end > places.size[k])
        return why = std::string(kindSections[k]) + " is full", false;
    }
    if (plan.functions() > places.records)
      return why = "it has more functions than records", false;
    if (object.longest > places.record || (object.personality && !places.handlers))
      return why = "its unwinding is of another form", false;
    size_t sections = 0;
    for (auto [kind, list] : {std::pair(Kind::Whole, &object.whole), std::pair(Kind::Debug, &object.debug)})
      for (uint32_t i : *list)
      {
        const std::string name = std::string(object.in.sectionName(i)) + (kind == Kind::Whole ? "#" + std::to_string(sections) : std::string());
        ++sections;
        auto slot = std::find_if(plan.slots.begin(), plan.slots.end(), [&](const Slot& s) { return s.kind == kind && plan.name(s) == name; });
        const uint64_t size = object.in.sections[i].size;
        if (slot == plan.slots.end() || (kind == Kind::Whole ? size != slot->room : size > slot->room || (name == ".debug_addr" && (slot->room - size) % 8 != 0)))
          return why = name + " outgrew its place", false;
      }
    // (a debug section that it does not have says nothing: padDebug)
    if (size_t(std::count_if(plan.slots.begin(), plan.slots.end(), [](const Slot& s) { return s.kind == Kind::Whole; })) != object.whole.size())
      return why = "it has fewer sections", false;
    return true;
  }

  // The name of the personality routine that the object's unwind records name: what the address they name it by holds.
  std::string_view routineOf(const Object& object)
  {
    const uint32_t s = symbolOf(*object.personality), section = object.in.symbolSections[s];
    const uint64_t at = object.in.symbols[s].value + uint64_t(object.personality->addend);
    for (const Relocation& r : object.relocations[section])
      if (r.offset == at && typeOf(r) == R_X86_64_64 && r.addend == 0)
        return object.in.symbolName(symbolOf(r));
    return {};
  }

  // A plan with a place for every item of the object and `room` for more.
  Plan planFor(Object& object, ElfRoom room)
  {
    // What there is beyond the items: a part of what they take, and at least so much (of a kind each).
    struct Extra
    {
      uint64_t part; // (one of so many parts; 0: none)
      uint64_t least[placedKinds];
      uint32_t pointers, records, names;
      uint64_t debugLeast, infoLeast;
    };
    static constexpr Extra extras[] = {
      {0, {0, 0, 0, 0, 0, 0}, 0, 0, 0, 0, 0},
      {16, {4096, 1024, 256, 64, 64, 512}, 16, 32, 32, 256, 4096},
      {4, {8192, 2048, 256, 128, 128, 1024}, 48, 32, 48, 512, 4096},
      {0, {524288, 32768, 4096, 1024, 4096, 32768}, 2048, 1024, 512, 65536, 262144}};
    const Extra& extra = extras[size_t(room)];
    auto more = [&](uint64_t size, uint64_t least) { return std::max(least, extra.part ? size / extra.part : 0); };
    Plan plan;
    std::string none;
    placeItems(plan, object, room, none);
    Places& places = plan.places;
    for (size_t k = 0; k < placedKinds; ++k)
    {
      const Kind kind = Kind(k);
      const uint32_t unused = extra.pointers && (kind == Kind::Relocated || kind == Kind::Data || object.pointers[k])
                                ? uint32_t(more(object.pointers[k], kind == Kind::Relocated ? extra.pointers : 8)) : 0;
      places.pointers[k] = object.pointers[k] + unused;
      places.size[k] = alignUp(alignUp(object.end[k], 16) + more(object.end[k], extra.least[k]) + 8 * uint64_t(unused) + (kind == Kind::Code ? 16 * extra.records : 0), 16);
    }
    places.record = uint32_t(alignUp(std::max<size_t>(object.longest, room == ElfRoom::None ? 0 : 64) + 8, 8));
    places.records = plan.functions() + extra.records;
    places.handlers = object.personality != nullptr;
    if (object.personality)
      plan.add(Kind::Routine, routineOf(object), 0, 0, 1);
    places.spares = extra.names;
    size_t number = 0;
    for (uint32_t i : object.whole)
      plan.add(Kind::Whole, std::string(object.in.sectionName(i)) + "#" + std::to_string(number++), 0, object.in.sections[i].size, 1);
    for (uint32_t i : object.debug)
    {
      std::string_view name = object.in.sectionName(i);
      const uint64_t size = object.in.sections[i].size;
      plan.add(Kind::Debug, name, 0, size + alignUp(more(size, name == ".debug_info" ? extra.infoLeast : extra.debugLeast), 8), 1);
    }
    if (room == ElfRoom::File && !object.debug.empty())
      for (const DebugSection& section : debugSections)
        if (section.room && std::none_of(object.debug.begin(), object.debug.end(), [&](uint32_t i) { return object.in.sectionName(i) == section.name; }))
          plan.add(Kind::Debug, section.name, 0, section.room, 1);
    return plan;
  }

  // A section of the placed object.
  struct Out
  {
    std::string name;
    SectionHeader header{};
    uint64_t relocations = 0;        // how many it has,
    Relocation* relocated = nullptr; // and where the next one goes
  };
}

void nameElfSymbolsWhole(std::string& object)
{
  Header header;
  std::vector<SectionHeader> sections;
  if (object.size() < sizeof header || memcmp(object.data(), "\x7f" "ELF\2\1", 6) != 0)
    return;
  memcpy(&header, object.data(), sizeof header);
  if (!readSections(object, header, sections))
    return;
  for (const SectionHeader& section : sections)
    if (section.type == SHT_SYMTAB && section.link < sections.size())
    {
      const SectionHeader& names = sections[section.link];
      if (names.offset > object.size() || names.size > object.size() - names.offset)
        return;
      char *at = object.data() + names.offset, *end = at + names.size;
      while ((at = static_cast<char*>(memchr(at, '@', size_t(end - at)))) != nullptr)
        *at++ = '$';
    }
}

bool placeElfObject(std::string_view bytes, std::string_view earlier, unsigned module, ElfRoom room, std::string& placed, bool& kept, std::string& why)
{
  Object object;
  if (!read(bytes, object.in, "the object", why) || !classify(object, why))
    return false;
  const Input& in = object.in;

  // The plan: the earlier object's where everything still fits, else a new one.
  Plan plan;
  Input last;
  kept = false;
  if (std::string ignored; !earlier.empty() && read(earlier, last, "the earlier object", ignored))
    for (uint32_t i = 1; i < last.sections.size() && !kept; ++i)
      if (last.sectionName(i) == placesSection && plan.read(last.data(i)))
      {
        Addresses before;
        std::copy(plan.places.fixed, plan.places.fixed + placedKinds, before.fixed);
        std::vector<Relocation> relocations;
        for (uint32_t k = 0; k < placedKinds; ++k)
          if (uint32_t r = last.relocationsOf[1 + k]; r && readArray(last.bytes, last.sections[r].offset, last.sections[r].size / sizeof(Relocation), relocations))
            for (const Relocation& relocation : relocations)
              if (typeOf(relocation) == R_X86_64_64)
                before.places[k].push_back(relocation.offset);
        kept = placeItems(plan, object, ElfRoom::Edits, why) && fits(plan, object, before, why);
      }
  if (!kept)
  {
    std::string impossible;
    if (object.personality && routineOf(object).empty())
      return why = "its personality routine is named in another form", false;
    for (std::vector<uint64_t>& unused : object.unused)
      unused.clear();
    plan = planFor(object, room);
    if (!fits(plan, object, {}, impossible))
      return why = "a new plan does not hold it: " + impossible, false;
  }
  const Places& places = plan.places;

  // The sections: each kind's (from section 1 on), the unwind records', the whole ones, the debug sections. All their sizes come first:
  // what is in them is then written into the file, once.
  std::vector<Out> out(1);
  std::vector<uint32_t> outOf(in.sections.size(), 0); // where each of the object's sections went (0: nowhere)
  std::vector<uint64_t> placeOf(in.sections.size(), 0);
  std::unordered_map<std::string_view, uint64_t, NameHash> jumpAt; // the places of the names of functions that have a jump there
  auto add = [&](std::string_view name, uint32_t type, uint64_t flags, uint64_t alignment, uint64_t size) -> uint32_t
  {
    Out& section = out.emplace_back();
    section.name = name;
    section.header.type = type;
    section.header.flags = flags;
    section.header.alignment = alignment;
    section.header.size = size;
    return uint32_t(out.size() - 1);
  };
  constexpr uint64_t flags[placedKinds] = {SHF_ALLOC | SHF_EXECINSTR, SHF_ALLOC, SHF_ALLOC | SHF_WRITE, SHF_ALLOC | SHF_WRITE, SHF_ALLOC | SHF_WRITE, SHF_ALLOC};
  uint64_t alignments[placedKinds];
  std::fill(alignments, alignments + placedKinds, 16);
  for (const Slot& slot : plan.slots)
    if (size_t(slot.kind) < placedKinds)
      alignments[size_t(slot.kind)] = std::max<uint64_t>(alignments[size_t(slot.kind)], slot.alignment);
  for (size_t k = 0; k < placedKinds; ++k)
  {
    for (const Item& item : object.items[k])
      alignments[k] = std::max(alignments[k], item.alignment);
    const uint32_t index = add(kindSections[k], Kind(k) == Kind::Zeroed ? SHT_NOBITS : SHT_PROGBITS, flags[k], alignments[k], places.size[k]);
    out[index].relocations = object.unused[k].size();
    for (const Item& item : object.items[k])
    {
      outOf[item.section] = index;
      placeOf[item.section] = item.at;
      for (size_t n = 0; n < item.jumps.size(); ++n)
        if (item.jumps[n] != item.at)
          jumpAt.emplace(item.names[n], item.jumps[n]);
    }
  }
  for (uint32_t i = 1; i < in.sections.size(); ++i) // (TPDE's empty .text, which a unit's low_pc may name)
    if (!outOf[i] && (in.sections[i].flags & SHF_EXECINSTR) && in.sections[i].size == 0)
      outOf[i] = 1 + uint32_t(Kind::Code);
  const uint32_t unwinding = add(".eh_frame", SHT_PROGBITS, SHF_ALLOC, 8, 0);
  for (uint32_t i : object.whole)
  {
    const SectionHeader& section = in.sections[i];
    outOf[i] = add(in.sectionName(i), section.type, section.flags & ~(SHF_GROUP | SHF_INFO_LINK | SHF_LINK_ORDER), section.alignment, section.size);
    out[outOf[i]].header.entrySize = section.entrySize;
  }
  std::vector<std::pair<uint32_t, uint32_t>> debug; // each debug section, and the object's of its name (0: it has none)
  for (const Slot& slot : plan.slots)
    if (slot.kind == Kind::Debug)
    {
      const auto from = std::find_if(object.debug.begin(), object.debug.end(), [&](uint32_t i) { return in.sectionName(i) == plan.name(slot); });
      debug.emplace_back(add(plan.name(slot), SHT_PROGBITS, 0, 1, slot.room), from == object.debug.end() ? 0 : *from);
      if (from != object.debug.end())
        outOf[*from] = debug.back().first;
      else if (plan.name(slot) == ".debug_info")
        out.back().relocations = 1;
    }
  const uint32_t withSymbols = uint32_t(out.size()); // (the sections up to here have a section symbol, by their number)
  for (uint32_t i = 1; i < in.sections.size(); ++i)
    if (outOf[i])
      out[outOf[i]].relocations += object.relocations[i].size();

  // The symbols: each section's, the object's local ones, then its global ones, the sections' places and the spare names.
  std::vector<Symbol> symbols(1);
  std::vector<uint32_t> symbolMap(in.symbols.size());
  std::vector<uint64_t> symbolAt(in.symbols.size()); // (of a symbol that a section and a place in it stand for: that place)
  std::string names(1, '\0');
  symbols.reserve(2 * size_t(withSymbols) + in.symbols.size() + places.spares);
  names.reserve(size_t(in.sections[in.sections[in.symbolTable].link].size) + 48 * (size_t(withSymbols) + places.spares));
  auto addName = [&](std::string_view name) -> uint32_t
  {
    if (name.empty())
      return 0;
    const uint32_t at = uint32_t(names.size());
    names.append(name);
    names.push_back('\0');
    return at;
  };
  for (uint32_t i = 1; i < withSymbols; ++i)
    symbols.push_back({0, STT_SECTION, 0, uint16_t(i), 0, 0});
  auto copySymbol = [&](uint32_t s) -> bool
  {
    const Symbol& symbol = in.symbols[s];
    const uint32_t section = in.symbolSections[s];
    const unsigned char type = elf::typeOf(symbol);
    if (section && !outOf[section] && type != STT_SECTION)
      return why = "a symbol of it is in " + std::string(in.sectionName(section)), false;
    // (A name of the object's own says nothing in an executable: a literal's is its text's hash.)
    if (type == STT_SECTION || (s < in.firstGlobal && section && out[outOf[section]].header.flags != flags[0] && !(out[outOf[section]].header.flags & SHF_TLS)))
    {
      symbolMap[s] = section ? outOf[section] : 0;
      symbolAt[s] = section ? placeOf[section] + symbol.value : 0;
      return true;
    }
    Symbol copy = symbol;
    const std::string_view name = in.symbolName(s);
    copy.name = addName(name);
    if (section)
    {
      copy.section = uint16_t(outOf[section]);
      copy.value += placeOf[section];
      if (s >= in.firstGlobal && !jumpAt.empty())
        if (auto jump = jumpAt.find(name); jump != jumpAt.end())
        {
          copy.value = jump->second;
          copy.size = 5;
        }
    }
    symbolMap[s] = uint32_t(symbols.size());
    symbols.push_back(copy);
    return true;
  };
  for (uint32_t s = 1; s < in.firstGlobal; ++s)
    if (!copySymbol(s))
      return false;
  const uint32_t firstGlobal = uint32_t(symbols.size());
  for (uint32_t s = in.firstGlobal; s < in.symbols.size(); ++s)
    if (!copySymbol(s))
      return false;
  // The entry of the unwind records: the object's own, or, where nothing in it handles an exception and its records have room for
  // handlers all the same, the earlier object's, its personality routine named by one of the addresses of no use.
  std::string entry = object.entry;
  uint32_t routine = 0;
  uint64_t routineAt = 0;
  constexpr uint32_t relocated = 1 + uint32_t(Kind::Relocated);
  if (kept && !object.personality && (places.handlers || entry.empty()))
  {
    std::string_view records = last.data(unwinding);
    entry = records.substr(0, std::min(records.size(), 4 + size_t(readAt<uint32_t>(records, 0))));
    std::string_view name;
    for (const Slot& slot : plan.slots)
      if (slot.kind == Kind::Routine)
        name = plan.name(slot);
    for (uint32_t s = in.firstGlobal; s < in.symbols.size(); ++s)
      if (in.symbolName(s) == name)
        routine = symbolMap[s];
    if (places.handlers && !routine)
    {
      routine = uint32_t(symbols.size());
      symbols.push_back({addName(name), STB_GLOBAL << 4, 0, 0, 0, 0});
    }
    if (routine && object.unused[size_t(Kind::Relocated)].empty())
      return why = "its unwinding is of another form", false;
    if (routine)
      routineAt = object.unused[size_t(Kind::Relocated)].back();
  }

  // The unwind records: the entry, then one of places.record bytes for each function's place, in their order, a place without a
  // function (an edit took it out) and the room behind the last included.
  struct Unwound
  {
    uint64_t at, room;
    const Record* record;
  };
  std::vector<Unwound> functions;
  if (!entry.empty())
  {
    entry.resize(alignUp(entry.size(), 8), '\0');
    writeAt<uint32_t>(entry.data(), 0, uint32_t(entry.size() - 4));
    functions.reserve(places.records);
    for (const Slot& slot : plan.slots)
      if (slot.kind == Kind::Code && slot.alignment)
        functions.push_back({slot.at, slot.room, nullptr});
    auto byPlace = [](const Unwound& a, const Unwound& b) { return a.at < b.at; };
    if (!std::is_sorted(functions.begin(), functions.end(), byPlace))
      std::sort(functions.begin(), functions.end(), byPlace);
    uint64_t spare = alignUp(places.fixed[size_t(Kind::Code)], 16);
    for (size_t left = places.records - functions.size(); left; --left)
    {
      functions.push_back({spare, left == 1 ? places.size[size_t(Kind::Code)] - spare : 16, nullptr});
      spare += 16;
    }
    out[unwinding].header.size = entry.size() + functions.size() * uint64_t(places.record);
    out[unwinding].relocations = functions.size() + (object.personality || routine);
    std::vector<const Record*> recordOf(in.sections.size());
    for (const Record& record : object.records)
      recordOf[record.code] = &record;
    size_t next = 0; // (the functions are mostly in the order of their places)
    for (const Item& item : object.items[size_t(Kind::Code)])
    {
      if (next == functions.size() || functions[next].at != item.at)
        next = size_t(std::lower_bound(functions.begin(), functions.end(), Unwound{item.at, 0, nullptr}, byPlace) - functions.begin());
      if (next == functions.size() || functions[next].at != item.at)
        return why = "a function of it has no place", false;
      const Record* record = functions[next++].record = recordOf[item.section];
      if (record && 21 + record->instructions.size() > places.record)
        return why = "a function's record is too long", false;
      out[unwinding].relocations += places.handlers && record && record->handlers;
    }
  }

  // What the layout is, in one number: an executable that has a symbol with it in its name was linked from an object laid out so.
  uint64_t layout = 0;
  {
    std::string text;
    for (uint32_t i = 1; i < withSymbols; ++i)
      text += out[i].name + " " + std::to_string(out[i].header.size) + " " + std::to_string(out[i].header.alignment) + "\n";
    for (uint32_t pointers : places.pointers)
      text += std::to_string(pointers) + " ";
    text += std::to_string(places.record) + " " + std::to_string(places.records) + " " + std::to_string(places.handlers) + "\n" + entry;
    layout = NameHash::hash(text.data(), text.size());
  }
  char number[64];
  for (uint32_t i = 1; i < withSymbols; ++i)
    if (i != unwinding)
    {
      snprintf(number, sizeof number, "kpp.place.%u.%016llx.%u", module, (unsigned long long)layout, i);
      symbols.push_back({addName(number), STB_GLOBAL << 4, 2, uint16_t(i), 0, 0}); // (hidden)
    }
  for (uint32_t i = 0; i < places.spares; ++i)
  {
    snprintf(number, sizeof number, "kpp.spare.%u.%u", module, i);
    symbols.push_back({addName(number), STB_GLOBAL << 4, 0, 1, 0, 0});
  }

  // The object's file: the sections, each one's relocations, the plan, the symbols, the names, the section headers.
  const uint32_t plain = add(placesSection, SHT_PROGBITS, SHF_EXCLUDE, 8, plan.size());
  add(".note.GNU-stack", SHT_PROGBITS, 0, 1, 0);
  const uint32_t contents = uint32_t(out.size());
  std::vector<std::pair<uint32_t, uint32_t>> relocating; // each section with relocations, and theirs
  for (uint32_t i = 1; i < contents; ++i)
    if (out[i].relocations)
    {
      const uint32_t r = add(".rela" + out[i].name, SHT_RELA, SHF_INFO_LINK, 8, out[i].relocations * sizeof(Relocation));
      out[r].header.entrySize = sizeof(Relocation);
      out[r].header.info = i;
      relocating.emplace_back(i, r);
    }
  const uint32_t table = add(".symtab", SHT_SYMTAB, 0, 8, symbols.size() * sizeof(Symbol));
  out[table].header.info = firstGlobal;
  out[table].header.entrySize = sizeof(Symbol);
  const uint32_t strings = add(".strtab", SHT_STRTAB, 0, 1, names.size());
  out[table].header.link = strings;
  const uint32_t sectionNames = add(".shstrtab", SHT_STRTAB, 0, 1, 0);
  std::string sectionStrings(1, '\0');
  for (uint32_t i = 1; i < out.size(); ++i)
  {
    out[i].header.name = uint32_t(sectionStrings.size());
    sectionStrings.append(out[i].name);
    sectionStrings.push_back('\0');
    if (out[i].header.type == SHT_RELA)
      out[i].header.link = table;
  }
  out[sectionNames].header.size = sectionStrings.size();
  uint64_t end = sizeof(Header);
  for (uint32_t i = 1; i < out.size(); ++i)
  {
    out[i].header.offset = end = alignUp(end, std::max<uint64_t>(out[i].header.alignment, 1));
    end += out[i].header.type == SHT_NOBITS ? 0 : out[i].header.size;
  }
  end = alignUp(end, 8);
  placed.assign(size_t(end) + out.size() * sizeof(SectionHeader), '\0');
  auto start = [&](uint32_t i) { return placed.data() + out[i].header.offset; };
  for (auto [section, relocations] : relocating)
    out[section].relocated = reinterpret_cast<Relocation*>(start(relocations));

  // What is in them.
  for (size_t k = 0; k < placedKinds; ++k)
    if (char* to = start(1 + uint32_t(k)); Kind(k) != Kind::Zeroed)
    {
      if (Kind(k) == Kind::Code)
        memset(to, '\xcc', size_t(places.size[k])); // (int3 between the functions)
      for (const Item& item : object.items[k])
      {
        Writer{to + item.at}.add(in.data(item.section).data(), size_t(item.size));
        for (const uint64_t at : item.jumps)
          if (at != item.at)
          {
            to[at] = '\xe9';
            writeAt<uint32_t>(to, size_t(at) + 1, uint32_t(item.at - at - 5));
          }
      }
    }
  for (uint32_t i : object.whole)
    Writer{start(outOf[i])}.add(in.data(i).data(), in.data(i).size());
  for (auto [to, i] : debug)
  {
    if (i)
      Writer{start(to)}.add(in.data(i).data(), in.data(i).size());
    if (!padDebug(out[to].name, start(to), i ? in.data(i).size() : 0, size_t(out[to].header.size)))
      return why = "it has a " + out[to].name + " of another form", false;
    if (!i && out[to].relocations) // (emptyUnit's: where its abbreviations are, a section that is as empty)
    {
      auto table = std::find_if(debug.begin(), debug.end(), [&](const std::pair<uint32_t, uint32_t>& d) { return out[d.first].name == ".debug_abbrev" && !d.second; });
      if (table == debug.end())
        return why = "it has abbreviations and no .debug_info", false;
      *out[to].relocated++ = {8, uint64_t(table->first) << 32 | R_X86_64_32, 0};
    }
  }
  // Their relocations: what named a section names the one its bytes went to.
  auto moved = [&](const Relocation& r, uint64_t offset) -> Relocation
  {
    const uint32_t s = symbolOf(r);
    return {offset, uint64_t(symbolMap[s]) << 32 | typeOf(r), r.addend + int64_t(symbolAt[s])};
  };
  for (uint32_t i = 1; i < in.sections.size(); ++i)
    if (outOf[i])
    {
      Relocation*& to = out[outOf[i]].relocated;
      for (const Relocation& r : object.relocations[i])
        *to++ = moved(r, r.offset + placeOf[i]);
    }
  for (size_t k = 0; k < placedKinds; ++k) // (the addresses of no use, one of them the personality routine's)
    for (uint64_t at : object.unused[k])
      *out[1 + k].relocated++ = {at, uint64_t(routine && 1 + k == relocated && at == routineAt ? routine : 1 + uint32_t(Kind::Code)) << 32 | R_X86_64_64, 0};
  for (auto [section, relocations] : relocating)
    if (Relocation *first = reinterpret_cast<Relocation*>(start(relocations)), *behind = out[section].relocated; !std::is_sorted(first, behind, byOffset))
      std::sort(first, behind, byOffset);
  if (!entry.empty())
  {
    char* const unwind = start(unwinding);
    Relocation*& to = out[unwinding].relocated;
    Writer{unwind}.add(entry.data(), entry.size());
    if (object.personality)
      *to++ = moved(*object.personality, object.personalityAt);
    else if (routine)
      *to++ = {8 + 11, uint64_t(relocated) << 32 | R_X86_64_PC32, int64_t(routineAt)};
    uint64_t at = entry.size();
    for (const Unwound& function : functions)
    {
      const Record* record = function.record;
      Writer writer{unwind + at};
      writer.add<uint32_t>(places.record - 4);
      writer.add<uint32_t>(uint32_t(at + 4));
      *to++ = {at + 8, uint64_t(1 + uint32_t(Kind::Code)) << 32 | R_X86_64_PC32, int64_t(function.at)};
      writer.add<uint32_t>(0);
      writer.add<uint32_t>(record ? record->range : uint32_t(function.room));
      writer.add<uint8_t>(places.handlers ? 4 : 0);
      if (places.handlers)
      {
        if (record && record->handlers)
          *to++ = moved(*record->handlers, at + 17);
        writer.add<uint32_t>(0);
      }
      if (record)
        writer.add(record->instructions.data(), record->instructions.size());
      at += places.record;
    }
  }
  plan.write({start(plain)});
  Writer{start(table)}.add(symbols.data(), symbols.size() * sizeof(Symbol));
  Writer{start(strings)}.add(names.data(), names.size());
  Writer{start(sectionNames)}.add(sectionStrings.data(), sectionStrings.size());
  Header header = in.header;
  header.sectionHeaders = end;
  header.sectionCount = uint16_t(out.size());
  header.sectionNames = uint16_t(sectionNames);
  memcpy(placed.data(), &header, sizeof(Header));
  Writer headers{placed.data() + end};
  for (const Out& section : out)
    headers.add(section.header);
  return true;
}
