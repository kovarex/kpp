// A link in place (elfinplace.hpp).
#include "elfinplace.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <thread>
#include <unordered_map>

#include "NameHash.hpp"
#include "Parallel.hpp"
#include "elfplaces.hpp"
#include "host.hpp"

#ifdef __unix__
#include <cerrno>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifndef __unix__
bool linkElfInPlace(const std::string&, const std::vector<std::string>&, const std::vector<std::string>&, ElfJumps&, std::string& why)
{
  return why = "not on this host", false;
}
ElfLinks::ElfLinks(const std::string& exe, const std::string& program, const std::string& response) : exe(exe), program(program), response(response) {}
int ElfLinks::link(const std::function<int()>& full, std::string&) { return full(); }
#else
namespace
{
  using namespace elf;

  struct ProgramHeader
  {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t address;
    uint64_t physical;
    uint64_t fileSize;
    uint64_t memorySize;
    uint64_t alignment;
  };
  static_assert(sizeof(ProgramHeader) == 56);

  constexpr uint32_t PT_TLS = 7;
  constexpr uint16_t ET_EXEC = 2, ET_DYN = 3;
  constexpr unsigned char STT_OBJECT = 1, STT_FUNC = 2, STT_TLS = 6, STT_GNU_IFUNC = 10, STB_LOCAL = 0;
  constexpr uint32_t SHN_ABS = 0xfff1;
  constexpr uint64_t DT_RELACOUNT = 0x6ffffff9;
  enum : uint32_t
  {
    R_X86_64_64 = 1,
    R_X86_64_PC32 = 2,
    R_X86_64_PLT32 = 4,
    R_X86_64_GLOB_DAT = 6,
    R_X86_64_JUMP_SLOT = 7,
    R_X86_64_RELATIVE = 8,
    R_X86_64_GOTPCREL = 9,
    R_X86_64_32 = 10,
    R_X86_64_32S = 11,
    R_X86_64_DTPOFF64 = 17,
    R_X86_64_TLSGD = 19,
    R_X86_64_TPOFF32 = 23,
    R_X86_64_PC64 = 24,
    R_X86_64_GOTPCRELX = 41,
    R_X86_64_REX_GOTPCRELX = 42
  };

  uint64_t alignUp(uint64_t at, uint64_t alignment) { return (at + alignment - 1) / alignment * alignment; }

  // What a global has in an executable: its bytes, and the addresses in it that the dynamic linker relocates, each by its distance from the
  // global's start.
  struct Contents
  {
    std::string bytes;
    std::vector<std::pair<uint64_t, int64_t>> addresses;

    bool operator==(const Contents&) const = default;
  };

  // The executable, its file mapped: what changes is changed in memory, and written once all of it is known.
  struct Executable
  {
    int file = -1;
    std::string_view bytes;
    Header header{};
    std::vector<SectionHeader> sections;
    std::vector<ProgramHeader> segments;
    std::vector<std::pair<uint64_t, uint64_t>> changed; // the places in the file that are to be written, and how many bytes there
    std::string end;     // what comes from `endAt` on, where the file grows
    uint64_t endAt = 0;
    const SectionHeader* relocations = nullptr; // .rela.dyn: `relative` addresses in the program, by their places, then the shared libraries' symbols
    uint64_t relative = 0;

    ~Executable()
    {
      if (this->bytes.data())
        munmap(const_cast<char*>(this->bytes.data()), this->bytes.size());
      if (this->file >= 0)
        close(this->file);
    }

    bool open(const std::string& path, std::string& why)
    {
      this->file = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
      if (this->file < 0)
        return why = errno == ETXTBSY ? "it runs" : "it cannot be opened", false;
      struct stat status;
      if (fstat(this->file, &status) != 0 || size_t(status.st_size) < sizeof(Header))
        return why = "it cannot be read", false;
      if (status.st_nlink != 1)
        return why = "it has another name", false;
      void* mapped = mmap(nullptr, size_t(status.st_size), PROT_READ | PROT_WRITE, MAP_PRIVATE, this->file, 0);
      if (mapped == MAP_FAILED)
        return why = "it cannot be mapped", false;
      this->bytes = std::string_view(static_cast<const char*>(mapped), size_t(status.st_size));
      memcpy(&this->header, this->bytes.data(), sizeof(Header));
      if (memcmp(this->header.ident, "\x7f" "ELF\2\1", 6) != 0 || (this->header.type != ET_EXEC && this->header.type != ET_DYN) || this->header.machine != 62 ||
          !readArray(this->bytes, this->header.sectionHeaders, this->header.sectionCount, this->sections) ||
          !readArray(this->bytes, this->header.programHeaders, this->header.programHeaderCount, this->segments) || this->header.sectionNames >= this->sections.size())
        return why = "it is no x86-64 executable", false;
      for (const SectionHeader& section : this->sections)
        if (section.type != SHT_NOBITS && (section.offset > this->bytes.size() || section.size > this->bytes.size() - section.offset))
          return why = "a section is not in it", false;
      this->relocations = this->section(".rela.dyn");
      if (const SectionHeader* dynamic = this->relocations ? this->section(".dynamic") : nullptr)
        for (uint64_t at = 0; at + 16 <= dynamic->size; at += 16)
          if (this->at<uint64_t>(dynamic->offset + at) == DT_RELACOUNT)
            this->relative = std::min(this->at<uint64_t>(dynamic->offset + at + 8), this->relocations->size / sizeof(Relocation));
      return true;
    }

    std::string_view data(const SectionHeader& section) const { return this->bytes.substr(size_t(section.offset), size_t(section.size)); }

    const SectionHeader* section(std::string_view name) const
    {
      for (const SectionHeader& section : this->sections)
      {
        std::string_view names = this->data(this->sections[this->header.sectionNames]);
        if (section.name + name.size() < names.size() && names.substr(section.name, name.size()) == name && names[section.name + name.size()] == '\0')
          return &section;
      }
      return nullptr;
    }

    template <class T>
    T at(uint64_t offset) const
    {
      T value{};
      if (offset <= this->bytes.size() && this->bytes.size() - offset >= sizeof(T))
        memcpy(&value, this->bytes.data() + offset, sizeof(T));
      return value;
    }

    void put(uint64_t offset, std::string_view what)
    {
      if (what.empty() || offset > this->bytes.size() || what.size() > this->bytes.size() - offset)
        return;
      memcpy(const_cast<char*>(this->bytes.data()) + offset, what.data(), what.size());
      this->changed.emplace_back(offset, what.size());
    }

    template <class T>
    void write(uint64_t offset, const T& value)
    {
      this->put(offset, std::string_view(reinterpret_cast<const char*>(&value), sizeof(T)));
    }

    // The section of the program that has an address, and where that is in the file (0: nowhere, for what starts as zeros).
    const SectionHeader* sectionAt(uint64_t address, bool threadLocal = false) const
    {
      for (size_t i = 1; i < this->sections.size(); ++i)
        if (const SectionHeader& section = this->sections[i];
            (section.flags & SHF_ALLOC) && ((section.flags & SHF_TLS) != 0) == threadLocal && address >= section.address && address < section.address + section.size)
          return &section;
      return nullptr;
    }
    uint64_t offsetOf(uint64_t address) const
    {
      const SectionHeader* section = this->sectionAt(address);
      return section && section->type != SHT_NOBITS ? section->offset + (address - section->address) : 0;
    }

    uint64_t relocationAt(uint64_t row) const { return this->relocations->offset + row * sizeof(Relocation); }

    // The rows of .rela.dyn for the addresses in the program from `start` to before `end`.
    std::pair<uint64_t, uint64_t> relocationsOf(uint64_t start, uint64_t end) const
    {
      auto from = [&](uint64_t address)
      {
        uint64_t first = 0, last = this->relative;
        while (first < last)
          if (uint64_t middle = (first + last) / 2; this->at<Relocation>(this->relocationAt(middle)).offset < address)
            first = middle + 1;
          else
            last = middle;
        return first;
      };
      return {from(start), from(end)};
    }

    Contents contentsOf(uint64_t address, uint64_t size) const
    {
      Contents contents;
      if (const uint64_t offset = this->offsetOf(address))
        contents.bytes = this->bytes.substr(size_t(offset), size_t(size));
      auto [first, last] = this->relocationsOf(address, address + size);
      for (uint64_t row = first; row < last; ++row)
      {
        const Relocation r = this->at<Relocation>(this->relocationAt(row));
        contents.addresses.emplace_back(r.offset - address, r.addend);
      }
      return contents;
    }
  };

  // A name some object has, and what the executable's symbol table says of it.
  struct Name
  {
    uint32_t entry = 0; // in .symtab; 0: it has none
    uint32_t entries = 0;
    Symbol symbol{};
  };

  // A placed object, and where its sections are in the executable.
  struct Placed
  {
    std::string bytes;
    Input in;
    std::vector<std::vector<Relocation>> relocations;
    std::vector<uint64_t> address; // of each section (of a debug section: where it starts in the executable's)
    std::vector<uint64_t> offset;  // in the file
    std::vector<char> found;
    std::vector<uint64_t> value;   // of each symbol
    std::vector<uint64_t> named;   // the address its name stands for: another place's than a function's own that has a jump there
    std::vector<char> known;
    uint32_t unwinding = 0;
    std::vector<Slot> slots;       // its places (elfplaces.hpp), what they are for by name
    std::string_view slotNames;

    // Whether a place in one of its sections is a global's still, whether it has the global or not.
    bool keeps(uint32_t section, uint64_t at, std::string_view name, uint64_t size) const
    {
      return std::any_of(this->slots.begin(), this->slots.end(), [&](const Slot& slot)
      {
        return slot.at == at && 1 + uint32_t(slot.kind) == section && slot.nameSize == name.size() && slot.room >= size && slot.name <= this->slotNames.size() &&
               this->slotNames.substr(slot.name, slot.nameSize) == name;
      });
    }
  };

  bool readFile(const std::string& path, std::string& bytes)
  {
    int file = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (file < 0)
      return false;
    struct stat status;
    bool good = fstat(file, &status) == 0;
    if (good)
      bytes.resize(size_t(status.st_size));
    for (size_t at = 0; good && at < bytes.size();)
    {
      ssize_t n = read(file, bytes.data() + at, bytes.size() - at);
      good = n > 0;
      at += size_t(std::max<ssize_t>(n, 0));
    }
    close(file);
    return good;
  }

  class Linking
  {
  public:
    Linking(const std::vector<std::string>& others, ElfJumps& jumps, std::string& why) : why(why), others(others), jumps(jumps)
    {
      for (auto [place, function] : jumps)
        this->jumpTo.emplace(function, place);
    }

    bool run(const std::string& path, const std::vector<std::string>& objects)
    {
      return this->exe.open(path, this->why) && this->readObjects(objects) && this->findNames() && this->findPlaces() && this->resolve() && this->relocate() &&
             this->jump() && this->nameSymbols() && this->writeAll();
    }

  private:
    using Names = std::unordered_map<std::string_view, Name, NameHash>;

    std::string& why;
    const std::vector<std::string>& others;
    ElfJumps& jumps;
    std::unordered_map<uint64_t, uint64_t> jumpTo; // the place with a jump to a function, by where the function is
    std::unordered_map<uint64_t, uint64_t> moved;  // the functions that this link moves: from where to where
    Executable exe;
    ProgramHeader threadLocals{};
    std::vector<Placed> objects;
    Names names;
    const SectionHeader* table = nullptr;
    const SectionHeader* strings = nullptr;
    std::vector<uint32_t> spare;                              // symbols of no use, to name anew
    std::vector<uint32_t> gone;                               // the ones of functions and globals that are no more
    std::vector<std::pair<std::string_view, Symbol>> added;   // the symbols the executable does not have yet
    // A global in the objects' places that they do not have any more: where it is, what it held.
    struct Kept
    {
      std::string_view name;
      uint64_t address;
      Contents contents;
    };
    std::vector<Kept> kept;
    struct Copied
    {
      std::string_view name;
      uint64_t from, to, size, room;
    };
    std::vector<Copied> copied; // the globals that an object has at `from`, where the executable has one of their name at `to`
    std::unordered_map<std::string_view, uint64_t> imports[2]; // a shared library's function by the address of its .plt entry, its data by that of its .got one
    bool importsRead = false;
    uint64_t replacedCall = ~uint64_t(0); // the place of a relocation that the one before it took away (R_X86_64_TLSGD)

    bool fail(std::string text)
    {
      this->why = std::move(text);
      return false;
    }

    // Where the thread-locals' segment starts, for a symbol of theirs: its value counts from there.
    uint64_t base(const Symbol& symbol) const { return elf::typeOf(symbol) == STT_TLS ? this->threadLocals.address : 0; }

    // The place of a thread-local's address from the thread's pointer, which is at the end of the segment.
    uint64_t threadOffset(uint64_t value) const
    {
      const ProgramHeader& segment = this->threadLocals;
      return value - segment.memorySize - ((0 - segment.address - segment.memorySize) & (segment.alignment - 1));
    }

    static bool isPlace(std::string_view name) { return name.starts_with("kpp.place."); }
    static bool isSpare(std::string_view name) { return name.starts_with("kpp.spare."); }
    // Whether C code cannot name it: a function of kpp's has its parameters in its name, what codegen makes a period.
    static bool isKpps(std::string_view name) { return name.find_first_of("(.:<") != std::string_view::npos; }

    bool readObjects(const std::vector<std::string>& paths)
    {
      this->objects.resize(paths.size());
      for (size_t n = 0; n < paths.size(); ++n)
      {
        Placed& object = this->objects[n];
        if (!readFile(paths[n], object.bytes) || !read(object.bytes, object.in, paths[n], this->why))
          return this->fail(paths[n] + " cannot be read");
        const Input& in = object.in;
        bool placed = false;
        object.relocations.resize(in.sections.size());
        for (uint32_t i = 1; i < in.sections.size(); ++i)
        {
          if (in.sectionName(i) == placesSection)
          {
            std::string_view plan = in.data(i);
            Places places;
            if (placed = plan.size() >= sizeof places; placed)
              memcpy(&places, plan.data(), sizeof places);
            if (!placed || places.version != Places::current || !readArray(plan, sizeof places, places.slots, object.slots))
              return this->fail(paths[n] + " is broken");
            object.slotNames = plan.substr(sizeof places + object.slots.size() * sizeof(Slot));
          }
          if (in.sectionName(i) == ".eh_frame")
            object.unwinding = i;
          if (uint32_t r = in.relocationsOf[i]; r && !readArray(in.bytes, in.sections[r].offset, in.sections[r].size / sizeof(Relocation), object.relocations[i]))
            return this->fail(paths[n] + " is broken");
        }
        if (!placed)
          return this->fail(paths[n] + " is no placed object");
        for (uint32_t s = in.firstGlobal; s < in.symbols.size(); ++s)
          this->names.try_emplace(in.symbolName(s));
      }
      return true;
    }

    // Each name's entry in the executable's symbol table.
    bool findNames()
    {
      this->table = this->exe.section(".symtab");
      if (!this->table || this->table->link >= this->exe.sections.size())
        return this->fail("the executable has no symbol table");
      this->strings = &this->exe.sections[this->table->link];
      const char* texts = this->exe.bytes.data() + this->strings->offset;
      const uint64_t textsSize = this->strings->size;
      if (textsSize == 0 || texts[textsSize - 1] != '\0')
        return this->fail("the executable's symbol names are broken");
      for (const ProgramHeader& segment : this->exe.segments)
        if (segment.type == PT_TLS)
          this->threadLocals = segment;
      const Symbol* symbols = reinterpret_cast<const Symbol*>(this->exe.bytes.data() + this->table->offset);
      const size_t count = this->table->size / sizeof(Symbol);
      constexpr size_t part = 8192;
      const size_t parts = (count + part - 1) / part;
      std::vector<std::vector<std::pair<Name*, uint32_t>>> found(parts);
      std::vector<std::vector<uint32_t>> spares(parts);
      parallelFor(parts, std::min(8u, std::max(1u, std::thread::hardware_concurrency())), [&](size_t p)
      {
        for (size_t i = std::max<size_t>(1, p * part), end = std::min(count, (p + 1) * part); i < end; ++i)
        {
          const Symbol& symbol = symbols[i];
          // (a hidden symbol is a local one in an executable; a local one of another object is not what a name means here)
          if (symbol.name >= textsSize || (bindingOf(symbol) == STB_LOCAL && (symbol.other & 3) == 0))
            continue;
          const char* text = texts + symbol.name;
          std::string_view name(text, strlen(text));
          if (auto at = this->names.find(name); at != this->names.end())
            found[p].emplace_back(&at->second, uint32_t(i));
          if (isSpare(name))
            spares[p].push_back(uint32_t(i));
        }
      });
      for (size_t p = 0; p < parts; ++p)
      {
        for (auto [name, entry] : found[p])
          if (++name->entries == 1)
          {
            name->entry = entry;
            name->symbol = symbols[entry];
          }
        this->spare.insert(this->spare.end(), spares[p].begin(), spares[p].end());
      }
      return true;
    }

    // Whether one of the other objects has a name in its string table: it uses it, or has it too.
    bool othersName(const std::vector<std::string_view>& names)
    {
      std::atomic<bool> named{false};
      parallelFor(this->others.size(), std::min(16u, std::max(1u, std::thread::hardware_concurrency())), [&](size_t n)
      {
        std::string bytes, ignored;
        Input in;
        if (named)
          return;
        if (!readFile(this->others[n], bytes) || !read(bytes, in, this->others[n], ignored))
          named = true; // (not known)
        for (uint32_t i = 1; i < in.sections.size() && !named; ++i)
          if (in.sections[i].type == SHT_STRTAB)
            for (std::string_view name : names) // (with the NUL after it: LLVM's back end has a name at the end of another)
              if (std::string_view texts = in.data(i); memmem(texts.data(), texts.size(), name.data(), name.size() + 1))
                named = true;
      });
      return named;
    }

    // Where each section of the objects is in the executable, and that it has no symbol there which its object lost.
    bool findPlaces()
    {
      for (Placed& object : this->objects)
      {
        const Input& in = object.in;
        object.address.resize(in.sections.size());
        object.offset.resize(in.sections.size());
        object.found.resize(in.sections.size());
        for (uint32_t s = in.firstGlobal; s < in.symbols.size(); ++s)
        {
          if (!isPlace(in.symbolName(s)))
            continue;
          const Name& name = this->names.find(in.symbolName(s))->second;
          const uint32_t i = in.symbolSections[s], section = name.symbol.section;
          if (name.entries != 1 || section == 0 || section >= this->exe.sections.size())
            return this->fail("it was linked with another layout of an object");
          const SectionHeader& to = this->exe.sections[section];
          object.found[i] = 1;
          object.address[i] = name.symbol.value;
          object.offset[i] = to.offset + (name.symbol.value - to.address);
          if (name.symbol.value < to.address || name.symbol.value - to.address > to.size || in.sections[i].size > to.size - (name.symbol.value - to.address))
            return this->fail("a section of an object is not in the executable's");
        }
        for (uint32_t i = 1; i < in.sections.size(); ++i)
          if ((in.sections[i].flags & SHF_ALLOC) && i != object.unwinding && !object.found[i])
            return this->fail("a section of an object has no place");
      }
      // The symbols the executable has in these places.
      struct Range
      {
        uint64_t start, end;
        const Placed* object;
        uint32_t section;
      };
      std::vector<Range> ranges[2]; // (thread-locals' apart: their addresses are in their segment)
      for (const Placed& object : this->objects)
        for (uint32_t i = 1; i < object.in.sections.size(); ++i)
          if (object.found[i] && (object.in.sections[i].flags & SHF_ALLOC) && object.in.sections[i].size)
            ranges[(object.in.sections[i].flags & SHF_TLS) != 0].push_back({object.address[i], object.address[i] + object.in.sections[i].size, &object, i});
      for (std::vector<Range>& list : ranges)
        std::sort(list.begin(), list.end(), [](const Range& a, const Range& b) { return a.start < b.start; });
      std::unordered_map<std::string_view, uint64_t, NameHash> defined; // what the objects define, where
      for (const Placed& object : this->objects)
        for (uint32_t s = object.in.firstGlobal; s < object.in.symbols.size(); ++s)
          if (uint32_t i = object.in.symbolSections[s]; i && object.found[i])
            defined.emplace(object.in.symbolName(s), object.address[i] + object.in.symbols[s].value - this->base(object.in.symbols[s]));
      const Symbol* symbols = reinterpret_cast<const Symbol*>(this->exe.bytes.data() + this->table->offset);
      const char* texts = this->exe.bytes.data() + this->strings->offset;
      const size_t count = this->table->size / sizeof(Symbol);
      std::vector<std::string_view> unnamed; // what no other object may name
      for (size_t i = 1; i < count; ++i)
      {
        const Symbol& symbol = symbols[i];
        const std::vector<Range>& places = ranges[elf::typeOf(symbol) == STT_TLS];
        const uint64_t address = symbol.value + this->base(symbol);
        if (places.empty() || address < places.front().start || address >= places.back().end)
          continue;
        auto after = std::upper_bound(places.begin(), places.end(), address, [](uint64_t v, const Range& r) { return v < r.start; });
        if (after == places.begin() || address >= (after - 1)->end || symbol.section == 0 || symbol.section >= this->exe.sections.size())
          continue;
        if (!(this->exe.sections[symbol.section].flags & SHF_ALLOC) || (bindingOf(symbol) == STB_LOCAL && (symbol.other & 3) == 0))
          continue;
        std::string_view name(texts + symbol.name);
        if (isPlace(name) || isSpare(name))
          continue;
        // A function of kpp's that none of the objects has any more is one that nothing names any more either: kpp's other objects are
        // the program's as it is now, and C's name no such function; a weak one, which several objects may have, where none of them has
        // its name. A function that moved leaves a jump in its place. A global that several objects may have, each the same (a literal,
        // a class's virtual functions), stays where the executable has it while the object there keeps its place: one of before the edit
        // that added it, which an undone edit takes back, has other things there. Then it goes too, or is where another object has it.
        auto now = defined.find(name);
        const bool weak = bindingOf(symbol) == STB_WEAK, gone = now == defined.end();
        if (!gone && now->second == symbol.value)
          continue;
        const Range& range = *(after - 1);
        const bool isGlobal = elf::typeOf(symbol) == STT_OBJECT && weak;
        if (isGlobal && range.object->keeps(range.section, address - range.start, name, symbol.size))
        {
          if (gone)
            this->kept.push_back({name, symbol.value, this->exe.contentsOf(symbol.value, symbol.size)});
        }
        else if (isGlobal || (gone && isKpps(name) && elf::typeOf(symbol) == STT_FUNC))
        {
          this->gone.push_back(uint32_t(i));
          if (weak)
            unnamed.push_back(name);
          if (!gone)
            this->names.find(name)->second = {};
        }
        else if (gone || elf::typeOf(symbol) != STT_FUNC || this->moved.emplace(symbol.value, now->second).first->second != now->second)
          return this->fail(std::string(name) + (gone ? " is gone" : " moved"));
      }
      if (!unnamed.empty() && this->othersName(unnamed))
        return this->fail(std::string(unnamed[0]) + " or something else is gone from an object, and another one names it");
      return true;
    }

    // Each symbol's value in the executable.
    bool resolve()
    {
      std::unordered_map<std::string_view, Symbol, NameHash> made; // the names it does not have yet
      for (Placed& object : this->objects)
      {
        const Input& in = object.in;
        object.value.resize(in.symbols.size());
        object.named.resize(in.symbols.size());
        object.known.resize(in.symbols.size());
        for (uint32_t s = 1; s < in.symbols.size(); ++s)
        {
          const Symbol& symbol = in.symbols[s];
          const uint32_t section = in.symbolSections[s];
          if (section)
          {
            object.value[s] = object.address[section] + symbol.value - this->base(symbol);
            object.known[s] = !object.found[section] ? 0 : elf::typeOf(symbol) == STT_TLS ? 2 : 1;
          }
          if (s < in.firstGlobal)
            continue;
          std::string_view name = in.symbolName(s);
          if (isPlace(name) || isSpare(name))
            continue;
          const Name& there = this->names.find(name)->second;
          if (there.entries > 1)
            return this->fail("the executable has " + std::string(name) + " twice");
          const unsigned char type = elf::typeOf(there.symbol);
          if (section)
          {
            if (!there.entries)
            {
              Symbol first = symbol;
              first.value = object.value[s];
              first.section = 0; // (the executable's section: nameSymbols)
              auto [at, isFirst] = made.emplace(name, first);
              if (isFirst)
                this->added.emplace_back(name, first);
              else if (bindingOf(symbol) != STB_WEAK || bindingOf(at->second) != STB_WEAK) // (else the first one is all of the program's)
                return this->fail("two objects define " + std::string(name));
              object.value[s] = at->second.value;
            }
            else if (there.symbol.section == 0)
              return this->fail(std::string(name) + " was undefined");
            else if (auto to = this->moved.find(there.symbol.value); there.symbol.value != object.value[s] && (to == this->moved.end() || to->second != object.value[s]))
            {
              if (bindingOf(symbol) != STB_WEAK || type == STT_TLS || type == STT_GNU_IFUNC)
                return this->fail(std::string(name) + " is defined elsewhere");
              if (type != STT_FUNC)
                this->copied.push_back({name, object.value[s], there.symbol.value, symbol.size, there.symbol.size});
              object.value[s] = there.symbol.value; // (another object's, the first the linker saw)
            }
            else if (there.symbol.value != object.value[s] || there.symbol.size != symbol.size || there.symbol.info != symbol.info)
            {
              Symbol changed = there.symbol;
              changed.value = object.value[s];
              changed.size = symbol.size;
              changed.info = (unsigned char)((there.symbol.info & 0xf0) | (symbol.info & 0xf));
              this->exe.write(this->table->offset + uint64_t(there.entry) * sizeof(Symbol), changed);
            }
          }
          else if (there.entries && there.symbol.section != 0 && there.symbol.section != SHN_ABS && type != STT_GNU_IFUNC)
          {
            object.value[s] = there.symbol.value;
            object.known[s] = type == STT_TLS ? 2 : 1;
          }
          // (else a shared library's, or nothing the executable has: asked for by the relocation that names it)
        }
      }
      // (what one object adds another may name)
      for (Placed& object : this->objects)
        for (uint32_t s = object.in.firstGlobal; !made.empty() && s < object.in.symbols.size(); ++s)
          if (!object.known[s])
            if (auto at = made.find(object.in.symbolName(s)); at != made.end())
            {
              object.value[s] = at->second.value;
              object.known[s] = elf::typeOf(at->second) == STT_TLS ? 2 : 1;
            }
      // The functions that moved: what named one until now names the place it had first, for all of the program.
      for (auto [from, to] : this->moved)
      {
        auto had = this->jumpTo.find(from);
        const uint64_t place = had == this->jumpTo.end() ? from : had->second;
        if (had != this->jumpTo.end())
          this->jumpTo.erase(had);
        if (place != to)
          this->jumpTo[to] = place;
      }
      for (Placed& object : this->objects)
      {
        object.named = object.value;
        for (uint32_t s = object.in.firstGlobal; s < object.in.symbols.size(); ++s)
          if (object.known[s] == 1)
          {
            if (auto to = this->moved.find(object.value[s]); to != this->moved.end() && !object.in.symbolSections[s])
              object.value[s] = to->second;
            auto place = this->jumpTo.find(object.value[s]);
            object.named[s] = place == this->jumpTo.end() ? object.value[s] : place->second;
          }
      }
      return true;
    }

    // The jumps: each function's that has one, over what its place held.
    bool jump()
    {
      const SectionHeader* text = this->exe.section(".text");
      this->jumps.clear();
      for (auto [function, place] : this->jumpTo)
        this->jumps.emplace_back(place, function);
      std::sort(this->jumps.begin(), this->jumps.end());
      for (size_t i = 0; i < this->jumps.size(); ++i)
      {
        auto [place, function] = this->jumps[i];
        if (!text || place < text->address || place - text->address > text->size || text->size - (place - text->address) < 5)
          return this->fail("a function that moved had no place in .text");
        if (i && this->jumps[i - 1].first == place)
          return this->fail("two functions that had one place moved to two");
        std::string code = "\xe9";
        const uint32_t distance = uint32_t(function - place - 5);
        code.append(reinterpret_cast<const char*>(&distance), 4);
        // (what is there now: nothing, in an object that this writes; in another one the jump it has)
        const uint64_t offset = text->offset + (place - text->address);
        bool written = false;
        for (const Placed& object : this->objects)
          if (const uint64_t at = place - object.address[1]; place >= object.address[1] && at < object.in.sections[1].size)
          {
            written = true;
            if (object.in.data(1).substr(size_t(at), 5) != "\xcc\xcc\xcc\xcc\xcc")
              return this->fail("the place that a function left has another one's code");
          }
        if (written || this->exe.bytes.substr(size_t(offset), 5) != code)
          this->exe.put(offset, code);
      }
      return true;
    }

    // The shared libraries' functions and data that the executable has an entry for: their .plt entry's address, their .got one's.
    void readImports()
    {
      this->importsRead = true;
      const SectionHeader *names = this->exe.section(".dynsym"), *plt = this->exe.section(".plt"), *jumps = this->exe.section(".rela.plt");
      if (!names || names->link >= this->exe.sections.size())
        return;
      std::string_view texts = this->exe.data(this->exe.sections[names->link]);
      auto nameOf = [&](const Relocation& r) -> std::string_view
      {
        Symbol symbol = this->exe.at<Symbol>(names->offset + (r.info >> 32) * sizeof(Symbol));
        return symbol.section == 0 && symbol.name < texts.size() ? std::string_view(texts.data() + symbol.name) : std::string_view();
      };
      if (plt && jumps)
        for (uint64_t i = 0; i < jumps->size / sizeof(Relocation) && 16 * (i + 2) <= plt->size; ++i)
        {
          Relocation r = this->exe.at<Relocation>(jumps->offset + i * sizeof(Relocation));
          const uint64_t entry = 16 + 16 * i, address = plt->address + entry; // (jmp *SLOT(%rip); push I; jmp HEADER)
          if (uint32_t(r.info) == R_X86_64_JUMP_SLOT && this->exe.at<uint16_t>(plt->offset + entry) == 0x25ff &&
              address + 6 + uint64_t(int64_t(this->exe.at<int32_t>(plt->offset + entry + 2))) == r.offset)
            this->imports[0].emplace(nameOf(r), address);
        }
      if (this->exe.relocations)
        for (uint64_t row = this->exe.relative; row < this->exe.relocations->size / sizeof(Relocation); ++row)
          if (Relocation r = this->exe.at<Relocation>(this->exe.relocationAt(row)); uint32_t(r.info) == R_X86_64_GLOB_DAT)
            this->imports[1].emplace(nameOf(r), r.offset);
    }

    uint64_t importOf(int kind, std::string_view name)
    {
      if (!this->importsRead)
        this->readImports();
      auto at = this->imports[kind].find(name);
      return at == this->imports[kind].end() ? 0 : at->second;
    }

    // One relocation of object's section i, applied in bytes (the section's, which are at address in the program). absolute: where it
    // wants an address the dynamic linker relocates.
    bool apply(Placed& object, uint32_t i, std::string& bytes, const Relocation& r, uint64_t address, bool loaded, std::vector<std::pair<uint64_t, uint64_t>>& absolute)
    {
      const uint32_t type = uint32_t(r.info), s = uint32_t(r.info >> 32);
      std::string_view name = object.in.symbolName(s);
      const uint64_t place = address + r.offset;
      if (place == this->replacedCall)
        return true;
      const size_t width = type == R_X86_64_64 || type == R_X86_64_PC64 || type == R_X86_64_DTPOFF64 ? 8 : 4;
      if (r.offset > bytes.size() || bytes.size() - r.offset < width)
        return this->fail("a relocation of " + std::string(object.in.sectionName(i)) + " is outside it");
      char* at = bytes.data() + r.offset;
      const bool known = object.known[s] != 0, threadLocal = object.known[s] == 2 || elf::typeOf(object.in.symbols[s]) == STT_TLS;
      // (a function that moved is named by the place it had first, wherever it goes later; debug information says where its code is)
      const uint64_t target = (loaded ? object.named[s] : object.value[s]) + uint64_t(r.addend);
      if (threadLocal != (type == R_X86_64_TPOFF32 || type == R_X86_64_TLSGD || type == R_X86_64_DTPOFF64))
        return this->fail("a relocation of " + std::string(name) + " is of a kind only a link applies (" + std::to_string(type) + ")");
      auto write32 = [&](uint64_t value, bool isSigned)
      {
        if (isSigned ? int64_t(value) != int64_t(int32_t(value)) : value != uint32_t(value))
          return this->fail(std::string(name) + " is out of reach");
        const uint32_t half = uint32_t(value);
        memcpy(at, &half, 4);
        return true;
      };
      switch (type)
      {
      case 0:
        return true;
      case R_X86_64_64:
        if (!known)
          break;
        if (loaded && this->exe.header.type == ET_DYN)
        {
          absolute.emplace_back(place, target);
          memset(at, 0, 8);
        }
        else
          memcpy(at, &target, 8);
        return true;
      case R_X86_64_PC64:
      {
        if (!known)
          break;
        const uint64_t value = target - place;
        memcpy(at, &value, 8);
        return true;
      }
      case R_X86_64_PC32:
        if (!known)
          break;
        return write32(target - place, true);
      case R_X86_64_PLT32:
        if (known)
          return write32(target - place, true);
        if (uint64_t entry = this->importOf(0, name))
          return write32(entry + uint64_t(r.addend) - place, true);
        break;
      case R_X86_64_32:
        if (!known)
          break;
        return write32(target, false);
      case R_X86_64_32S:
        if (!known)
          break;
        return write32(target, true);
      case R_X86_64_GOTPCREL:
      case R_X86_64_GOTPCRELX:
      case R_X86_64_REX_GOTPCRELX:
        if (known && type != R_X86_64_GOTPCREL && r.offset >= 2)
        {
          // As lld relaxes them: mov SYMBOL@GOTPCREL(%rip), REG to lea, a call or a jump through the entry to a direct one.
          unsigned char* code = reinterpret_cast<unsigned char*>(at);
          if (code[-2] == 0x8b)
          {
            code[-2] = 0x8d;
            return write32(target - place, true);
          }
          if (code[-2] == 0xff && code[-1] == 0x15)
          {
            code[-2] = 0x67;
            code[-1] = 0xe8;
            return write32(target - place, true);
          }
          break;
        }
        if (uint64_t entry = known ? 0 : this->importOf(1, name))
          return write32(entry + uint64_t(r.addend) - place, true);
        break;
      case R_X86_64_DTPOFF64: // (debug information's: from the segment's start)
        if (!known || loaded)
          break;
        memcpy(at, &target, 8);
        return true;
      case R_X86_64_TPOFF32:
        if (!known || this->threadLocals.type != PT_TLS)
          break;
        return write32(this->threadOffset(target), true);
      case R_X86_64_TLSGD:
      {
        // As lld relaxes it in an executable: lea SYMBOL@TLSGD(%rip), %rdi and call __tls_get_addr, sixteen bytes with their prefixes,
        // to mov %fs:0, %rax and lea SYMBOL@TPOFF(%rax), %rax. The call's relocation, which is the next one, falls away.
        static constexpr unsigned char lea[4] = {0x66, 0x48, 0x8d, 0x3d}, call[4] = {0x66, 0x66, 0x48, 0xe8};
        static constexpr unsigned char offset[16] = {0x64, 0x48, 0x8b, 0x04, 0x25, 0, 0, 0, 0, 0x48, 0x8d, 0x80, 0, 0, 0, 0};
        if (!known || this->threadLocals.type != PT_TLS || r.offset < 4 || bytes.size() - r.offset < 12 || memcmp(at - 4, lea, 4) != 0 || memcmp(at + 4, call, 4) != 0)
          break;
        memcpy(at - 4, offset, sizeof offset);
        this->replacedCall = place + 8;
        at += 8;
        return write32(this->threadOffset(target) + 4, true);
      }
      default:
        return this->fail("a relocation of a kind only a link applies (" + std::to_string(type) + ")");
      }
      return this->fail(std::string(name) + " is nothing the executable has");
    }

    // The global at an address made these contents: false where it has addresses at other places than they.
    bool write(uint64_t address, uint64_t size, const Contents& contents)
    {
      const Contents now = this->exe.contentsOf(address, size);
      if (now == contents)
        return true;
      if (now.bytes.size() != contents.bytes.size() || now.addresses.size() != contents.addresses.size())
        return false;
      for (size_t i = 0; i < now.addresses.size(); ++i)
        if (now.addresses[i].first != contents.addresses[i].first)
          return false;
      this->exe.put(this->exe.offsetOf(address), contents.bytes);
      const uint64_t first = this->exe.relocationsOf(address, address + size).first;
      for (size_t i = 0; i < contents.addresses.size(); ++i)
        this->exe.write(this->exe.relocationAt(first + i), Relocation{address + contents.addresses[i].first, R_X86_64_RELATIVE, contents.addresses[i].second});
      return true;
    }

    // The objects' sections, relocated, over the earlier ones.
    bool relocate()
    {
      for (Placed& object : this->objects)
      {
        const Input& in = object.in;
        std::vector<std::pair<uint64_t, uint64_t>> absolute;
        for (uint32_t i = 1; i < in.sections.size(); ++i)
        {
          if (!object.found[i] || in.sections[i].type == SHT_NOBITS)
            continue;
          std::string bytes(in.data(i));
          const bool loaded = (in.sections[i].flags & SHF_ALLOC) != 0;
          absolute.clear();
          for (const Relocation& r : object.relocations[i])
            if (!this->apply(object, i, bytes, r, object.address[i], loaded, absolute))
              return false;
          this->exe.put(object.offset[i], bytes);
          if (!loaded || this->exe.header.type != ET_DYN || in.sections[i].size == 0)
            continue;
          // The addresses in it that the dynamic linker relocates: as many as before.
          auto [first, last] = this->exe.relocationsOf(object.address[i], object.address[i] + in.sections[i].size);
          if (last - first != absolute.size())
            return this->fail(std::string(in.sectionName(i)) + " has " + std::to_string(absolute.size()) + " addresses, not " + std::to_string(last - first));
          std::sort(absolute.begin(), absolute.end());
          std::string entries;
          for (auto [place, value] : absolute)
          {
            Relocation r{place, R_X86_64_RELATIVE, int64_t(value)};
            entries.append(reinterpret_cast<const char*>(&r), sizeof r);
          }
          if (!entries.empty())
            this->exe.put(this->exe.relocationAt(first), entries);
        }
        if (object.unwinding && in.sections[object.unwinding].size && !this->unwind(object))
          return false;
      }
      // The globals of several objects, each where the executable has it: what it had there, or what the object says that has it now.
      for (const Kept& global : this->kept)
        if (!this->write(global.address, global.contents.bytes.size(), global.contents))
          return this->fail(std::string(global.name) + ", which an object no longer has, cannot stay");
      for (const Copied& global : this->copied)
        if (global.size != global.room || (this->exe.offsetOf(global.from) != 0) != (this->exe.offsetOf(global.to) != 0) ||
            !this->write(global.to, global.size, this->exe.contentsOf(global.from, global.size)))
          return this->fail(std::string(global.name) + " has another form now");
      return true;
    }

    // The unwind records of an object: each over the earlier one of the same place in the order of the functions, which .eh_frame_hdr's
    // table finds, and the table's rows for them.
    bool unwind(Placed& object)
    {
      const SectionHeader *header = this->exe.section(".eh_frame_hdr"), *frames = this->exe.section(".eh_frame");
      const Input& in = object.in;
      const uint32_t i = object.unwinding;
      if (!header || !frames || this->exe.at<uint32_t>(header->offset) != 0x3b031b01) // (version 1; pcrel sdata4, udata4, datarel sdata4)
        return this->fail("the executable's table of unwind records is of another form");
      const uint64_t rows = this->exe.at<uint32_t>(header->offset + 8);
      auto startOf = [&](uint64_t row) { return header->address + uint64_t(int64_t(this->exe.at<int32_t>(header->offset + 12 + 8 * row))); };
      auto recordOf = [&](uint64_t row) { return header->address + uint64_t(int64_t(this->exe.at<int32_t>(header->offset + 16 + 8 * row))); };
      const uint64_t text = object.address[1], textEnd = text + in.sections[1].size;
      uint64_t first = 0, last = rows;
      while (first < last)
        if (uint64_t middle = (first + last) / 2; startOf(middle) < text)
          first = middle + 1;
        else
          last = middle;
      std::vector<Relocation>& relocations = object.relocations[i]; // (by their offsets)
      std::string bytes(in.data(i));
      auto word = [&](size_t at) { uint32_t v; memcpy(&v, bytes.data() + at, 4); return v; };
      const size_t entrySize = 4 + size_t(word(0));
      size_t next = 0;
      std::vector<std::pair<uint64_t, uint64_t>> none;
      // The entry (CIE): the one the first record names, which is this object's alone where it has a personality routine.
      if (first >= rows)
        return this->fail("a function has no unwind record");
      auto fileOf = [&](uint64_t address) { return frames->offset + (address - frames->address); };
      const uint64_t entry = recordOf(first) + 4 - this->exe.at<uint32_t>(fileOf(recordOf(first) + 4));
      {
        std::string mine = bytes.substr(0, entrySize);
        std::string theirs(this->exe.bytes.substr(size_t(fileOf(entry)), entrySize));
        const bool personality = next < relocations.size() && relocations[next].offset < entrySize;
        if (personality)
        {
          const Relocation& r = relocations[next++];
          std::string all = bytes;
          if (!this->apply(object, i, all, r, entry, true, none))
            return false;
          mine = all.substr(0, entrySize);
          const int64_t before = int64_t(this->exe.at<int32_t>(fileOf(entry) + r.offset));
          const uint64_t pointer = entry + r.offset + uint64_t(before);
          if (pointer < object.address[3] || pointer >= object.address[3] + in.sections[3].size)
            return this->fail("the unwind records' entry is another object's");
          theirs.replace(size_t(r.offset), 4, mine, size_t(r.offset), 4);
          this->exe.put(fileOf(entry) + r.offset, mine.substr(size_t(r.offset), 4));
        }
        if (mine != theirs)
          return this->fail("the unwind records' entry is another one");
      }
      std::string table;
      uint64_t row = first;
      for (size_t at = entrySize; at < bytes.size(); ++row)
      {
        const size_t size = 4 + size_t(word(at));
        if (row >= rows || startOf(row) >= textEnd)
          return this->fail("a function has no unwind record");
        const uint64_t record = recordOf(row);
        if (this->exe.at<uint32_t>(fileOf(record)) != size - 4 || record + 4 - this->exe.at<uint32_t>(fileOf(record) + 4) != entry)
          return this->fail("a function's unwind record is of another form");
        std::string mine = bytes.substr(at, size);
        const uint32_t back = this->exe.at<uint32_t>(fileOf(record) + 4);
        memcpy(mine.data() + 4, &back, 4);
        uint64_t start = 0;
        for (; next < relocations.size() && relocations[next].offset < at + size; ++next)
        {
          Relocation r = relocations[next];
          r.offset -= at;
          if (!this->apply(object, i, mine, r, record, true, none))
            return false;
          if (r.offset == 8)
          {
            int32_t distance;
            memcpy(&distance, mine.data() + 8, 4);
            start = record + 8 + uint64_t(int64_t(distance));
          }
        }
        const int32_t columns[2] = {int32_t(start - header->address), int32_t(record - header->address)};
        table.append(reinterpret_cast<const char*>(columns), 8);
        this->exe.put(fileOf(record), std::move(mine));
        at += size;
      }
      if (row < rows && startOf(row) < textEnd)
        return this->fail("the executable has more unwind records of an object than it");
      this->exe.put(header->offset + 12 + 8 * first, std::move(table));
      return true;
    }

    // The symbols the executable does not have: each takes the entry of a spare one, its name behind the others at the end of the file, before
    // the section headers.
    bool nameSymbols()
    {
      // (a symbol of what is gone takes a spare one's name: the added ones have the spare entries first)
      if (!this->gone.empty())
      {
        if (this->spare.empty())
          return this->fail("the executable has no spare symbols left");
        const Symbol unused = this->exe.at<Symbol>(this->table->offset + uint64_t(this->spare[0]) * sizeof(Symbol));
        this->spare.insert(this->spare.end(), this->gone.begin(), this->gone.end());
        for (size_t k = std::max(this->added.size(), this->spare.size() - this->gone.size()); k < this->spare.size(); ++k)
          this->exe.write(this->table->offset + uint64_t(this->spare[k]) * sizeof(Symbol), unused);
      }
      if (this->added.empty())
        return true;
      if (this->added.size() > this->spare.size())
        return this->fail("the executable has no spare symbols left");
      const uint64_t end = this->strings->offset + this->strings->size;
      if (end > this->exe.header.sectionHeaders || this->exe.header.sectionHeaders - end >= 8 ||
          this->exe.header.sectionHeaders + this->exe.sections.size() * sizeof(SectionHeader) != this->exe.bytes.size())
        return this->fail("the executable's symbol names are not at its end");
      std::string names;
      for (size_t k = 0; k < this->added.size(); ++k)
      {
        auto [name, symbol] = this->added[k];
        symbol.name = uint32_t(this->strings->size + names.size());
        const bool threadLocal = elf::typeOf(symbol) == STT_TLS;
        const uint64_t address = symbol.value + this->base(symbol);
        for (size_t i = 1; i < this->exe.sections.size() && !symbol.section; ++i)
          if (const SectionHeader& section = this->exe.sections[i]; (section.flags & SHF_ALLOC) && ((section.flags & SHF_TLS) != 0) == threadLocal && address >= section.address &&
                                                                    address < section.address + section.size)
            symbol.section = uint16_t(i);
        names.append(name);
        names.push_back('\0');
        this->exe.write(this->table->offset + uint64_t(this->spare[k]) * sizeof(Symbol), symbol);
      }
      const uint64_t headers = alignUp(end + names.size(), 8);
      std::vector<SectionHeader> sections = this->exe.sections;
      sections[this->table->link].size += names.size();
      names.resize(size_t(headers - end), '\0');
      names.append(reinterpret_cast<const char*>(sections.data()), sections.size() * sizeof(SectionHeader));
      this->exe.end = std::move(names);
      this->exe.endAt = end;
      Header changed = this->exe.header;
      changed.sectionHeaders = headers;
      this->exe.write(0, changed);
      return true;
    }

    bool writeAll()
    {
      // The build id: another one for another program, made of the last one and what changed.
      if (const SectionHeader* note = this->exe.section(".note.gnu.build-id"); note && note->size > 16)
      {
        std::string id(this->exe.data(*note).substr(16));
        uint64_t seed = NameHash::hash(id.data(), id.size()) ^ NameHash::hash(this->exe.end.data(), this->exe.end.size());
        for (const auto& [offset, size] : this->exe.changed)
          seed = NameHash::hash(this->exe.bytes.data() + offset, size) ^ (seed * 0x9E3779B97F4A7C15ull + offset);
        for (size_t at = 0; at < id.size(); ++at)
        {
          if (at % 8 == 0)
            seed = seed * 0xC2B2AE3D27D4EB4Full + 1;
          id[at] = char(seed >> (8 * (7 - at % 8)));
        }
        this->exe.put(note->offset + 16, std::move(id));
      }
      auto write = [&](std::string_view bytes, uint64_t offset)
      {
        for (size_t at = 0; at < bytes.size();)
        {
          ssize_t n = pwrite(this->exe.file, bytes.data() + at, bytes.size() - at, off_t(offset + at));
          if (n <= 0)
            return this->fail("it cannot be written");
          at += size_t(n);
        }
        return true;
      };
      // (by their places, the ones that touch in one write)
      std::vector<std::pair<uint64_t, uint64_t>>& changed = this->exe.changed;
      std::sort(changed.begin(), changed.end());
      for (size_t i = 0; i < changed.size();)
      {
        const uint64_t start = changed[i].first;
        uint64_t end = start;
        for (; i < changed.size() && changed[i].first <= end; ++i)
          end = std::max(end, changed[i].first + changed[i].second);
        if (!write(this->exe.bytes.substr(size_t(start), size_t(end - start)), start))
          return false;
      }
      return write(this->exe.end, this->exe.endAt);
    }
  };
}

bool linkElfInPlace(const std::string& exe, const std::vector<std::string>& objects, const std::vector<std::string>& others, ElfJumps& jumps, std::string& why)
{
  return Linking(others, jumps, why).run(exe, objects);
}

namespace
{
  // What tells an executable written in place from the one a full link gives of the same files, "" for nothing: their sections, but for
  // the build id, the order of the symbols (the shared libraries' too, and that of their places) and the spare ones, and
  // - the jumps, and what names their places where the second names their functions;
  // - the globals that several objects may have (weak ones), which the first can have in the place of an object that has them no more: what
  //   they hold is compared, and what names them;
  // - the functions of shared libraries that nothing calls any more, which the first keeps its entries for: the second has all the rest at
  //   other places then, and only its imports are compared.
  class Differences
  {
  public:
    Differences(const ElfJumps& jumps) : jumps(jumps) {}

    std::string find(const std::string& inPlace, const std::string& linked)
    {
      const Executable &a = this->mine, &b = this->theirs;
      std::string why;
      if (!this->mine.open(inPlace, why) || !this->theirs.open(linked, why))
        return why;
      this->imported[0] = importsOf(a);
      this->imported[1] = importsOf(b);
      if (const std::string left = this->importsLeft(); !left.empty())
      {
        fprintf(stderr, "kpp: KPP_CHECK_LINK: %s is not compared: it still has%s, which nothing names any more\n", inPlace.c_str(), left.c_str());
        return {};
      }
      if (a.header.entry != b.header.entry || a.sections.size() != b.sections.size() || a.segments.size() != b.segments.size() ||
          (a.segments.size() && memcmp(a.segments.data(), b.segments.data(), a.segments.size() * sizeof(ProgramHeader)) != 0))
        return "the headers";
      std::string found = this->symbols() + this->imports() + this->relocations();
      std::string_view names = b.data(b.sections[b.header.sectionNames]);
      for (size_t i = 1; i < b.sections.size(); ++i)
      {
        SectionHeader x = a.sections[i], y = b.sections[i];
        std::string name(names.data() + y.name);
        if (name == ".symtab" || name == ".strtab" || name == ".shstrtab" || name == ".note.gnu.build-id")
          continue;
        const bool compared = name == ".rela.dyn" || name == ".rela.plt" || name == ".dynsym" || name == ".dynstr" || name == ".gnu.version" ||
                              name == ".gnu.version_r" || name == ".gnu.hash" || name == ".hash"; // (by imports and relocations)
        if (x.type != y.type || x.flags != y.flags || x.address != y.address || x.offset != y.offset || x.size != y.size)
          found += " " + name + "'s header;";
        else if (compared)
          continue;
        else if (std::string_view p = x.type == SHT_NOBITS ? std::string_view() : a.data(x), q = y.type == SHT_NOBITS ? std::string_view() : b.data(y); p != q)
          for (size_t at = 0; at < p.size(); ++at)
            if (p[at] != q[at])
            {
              const size_t same = this->allowed(name, p, q, at, x.address);
              if (!same)
              {
                char place[64];
                snprintf(place, sizeof place, " at %#llx;", (unsigned long long)(x.address + at));
                found += " " + name + place;
                break;
              }
              at += same - 1;
            }
      }
      return found;
    }

  private:
    // A global of the first executable that is elsewhere in the second one, or not in it (other: 0).
    struct Elsewhere
    {
      uint64_t start, end, other;
    };

    // What an executable has of the shared libraries: its dynamic symbols' names, each with its version, all there is to each, sorted; and
    // where it has a function's .plt entry, that one's address in .got.plt, the address of data in .got.
    struct Imports
    {
      std::vector<std::string> names, symbols;
      std::unordered_map<std::string, uint64_t> places[3];
    };

    const ElfJumps& jumps;
    Executable mine, theirs;
    std::vector<Elsewhere> elsewhere; // by their places
    Imports imported[2];              // the first one's, the second one's
    std::unordered_map<uint64_t, uint64_t> importsTo; // where the second has the first one's place of a library's symbol

    const Elsewhere* elsewhereAt(uint64_t address) const
    {
      auto after = std::upper_bound(this->elsewhere.begin(), this->elsewhere.end(), address, [](uint64_t a, const Elsewhere& e) { return a < e.start; });
      return after != this->elsewhere.begin() && address < (after - 1)->end ? &*(after - 1) : nullptr;
    }

    // Where the second executable has what the first has at an address (0: nothing it has at another one).
    uint64_t to(uint64_t place) const
    {
      if (const Elsewhere* global = this->elsewhereAt(place))
        return global->other ? global->other + (place - global->start) : 0;
      if (auto import = this->importsTo.find(place); import != this->importsTo.end())
        return import->second;
      auto found = std::lower_bound(this->jumps.begin(), this->jumps.end(), std::pair(place, uint64_t(0)));
      return found != this->jumps.end() && found->first == place ? found->second : 0;
    }

    // Where the first differs from the second at `at` of a section: the bytes from there on that may, 0 for another difference.
    size_t allowed(const std::string& section, std::string_view p, std::string_view q, size_t at, uint64_t address) const
    {
      if (section == ".text" && this->to(address + at))
        return 5;
      if (address)
        if (const Elsewhere* global = this->elsewhereAt(address + at))
          return size_t(global->end - (address + at));
      for (size_t start = at < 3 ? 0 : at - 3; start <= at && start + 4 <= p.size(); ++start)
      {
        int32_t x, y;
        memcpy(&x, p.data() + start, 4);
        memcpy(&y, q.data() + start, 4);
        const uint64_t end = address + start + 4;
        if (uint64_t other = this->to(end + uint64_t(int64_t(x))); other && other == end + uint64_t(int64_t(y)))
          return start + 4 - at;
      }
      for (size_t start = at < 7 ? 0 : at - 7; !address && start <= at && start + 8 <= p.size(); ++start) // (debug information's)
      {
        uint64_t x, y;
        memcpy(&x, p.data() + start, 8);
        memcpy(&y, q.data() + start, 8);
        if (uint64_t other = this->to(x); other && other == y)
          return start + 8 - at;
      }
      return 0;
    }

    static Imports importsOf(const Executable& e)
    {
      Imports all;
      const SectionHeader *table = e.section(".dynsym"), *versions = e.section(".gnu.version"), *needed = e.section(".gnu.version_r");
      if (!table || table->link >= e.sections.size())
        return all;
      std::string_view texts = e.data(e.sections[table->link]);
      auto text = [&](uint32_t at) { return at < texts.size() ? std::string(texts.data() + at) : std::string(); };
      std::unordered_map<uint16_t, std::string> versionNames;
      for (uint64_t library = needed ? needed->offset : 0, next = 1; library && next; library += next)
      {
        next = e.at<uint32_t>(library + 12);
        for (uint64_t at = library + e.at<uint32_t>(library + 8), more = 1; more; at += more)
        {
          versionNames[e.at<uint16_t>(at + 6)] = text(e.at<uint32_t>(at + 8));
          more = e.at<uint32_t>(at + 12);
        }
      }
      for (uint64_t i = 0; i < table->size / sizeof(Symbol); ++i)
      {
        Symbol symbol = e.at<Symbol>(table->offset + i * sizeof(Symbol));
        all.names.push_back(text(symbol.name) + "@" + (versions ? versionNames[e.at<uint16_t>(versions->offset + 2 * i) & 0x7fff] : std::string()));
        symbol.name = 0;
        all.symbols.push_back(all.names.back());
        all.symbols.back().append(reinterpret_cast<const char*>(&symbol), sizeof symbol);
      }
      std::sort(all.symbols.begin(), all.symbols.end());
      auto name = [&](const Relocation& r) { return (r.info >> 32) < all.names.size() ? all.names[size_t(r.info >> 32)] : std::string(); };
      if (const SectionHeader *rows = e.section(".rela.plt"), *plt = e.section(".plt"); rows && plt)
        for (uint64_t i = 0; i < rows->size / sizeof(Relocation); ++i)
        {
          const Relocation r = e.at<Relocation>(rows->offset + i * sizeof(Relocation));
          all.places[0].emplace(name(r), plt->address + 16 * (i + 1));
          all.places[1].emplace(name(r), r.offset);
        }
      if (const SectionHeader* rows = e.relocations)
        for (uint64_t i = e.relative; i < rows->size / sizeof(Relocation); ++i)
          if (const Relocation r = e.at<Relocation>(e.relocationAt(i)); uint32_t(r.info) == R_X86_64_GLOB_DAT)
            all.places[2].emplace(name(r), r.offset);
      return all;
    }

    // The shared libraries' symbols that the first has beside all those of the second ("": none, or the second has others).
    std::string importsLeft() const
    {
      std::vector<std::string> a = this->imported[0].names, b = this->imported[1].names, left;
      std::sort(a.begin(), a.end());
      std::sort(b.begin(), b.end());
      if (!std::includes(a.begin(), a.end(), b.begin(), b.end()))
        return {};
      std::set_difference(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(left));
      std::string names;
      for (const std::string& name : left)
        names += " " + name;
      return names;
    }

    // The shared libraries' symbols: that both have the same ones, and where the second has the first one's places of them.
    std::string imports()
    {
      const Imports &a = this->imported[0], &b = this->imported[1];
      if (a.symbols != b.symbols)
        return " the shared libraries' symbols;";
      for (size_t k = 0; k < std::size(a.places); ++k)
        for (const auto& [name, place] : a.places[k])
          if (auto other = b.places[k].find(name); other == b.places[k].end() || b.places[k].size() != a.places[k].size())
            return " the places of " + name + ";";
          else if (other->second != place)
            this->importsTo.emplace(place, other->second);
      return {};
    }

    // The addresses that the dynamic linker relocates, by their places: the same ones, but for what is in a global that is elsewhere.
    std::string relocations()
    {
      struct Row
      {
        uint64_t place;
        uint32_t type;
        std::string_view name;
        uint64_t addend;
      };
      std::vector<Row> rows[2];
      for (size_t e = 0; e < 2; ++e)
      {
        const Executable& executable = e ? this->theirs : this->mine;
        for (uint64_t i = 0; executable.relocations && i < executable.relocations->size / sizeof(Relocation); ++i)
        {
          const Relocation r = executable.at<Relocation>(executable.relocationAt(i));
          if (this->elsewhereAt(r.offset))
            continue;
          auto import = e ? this->importsTo.end() : this->importsTo.find(r.offset);
          const std::vector<std::string>& names = this->imported[e].names;
          rows[e].push_back({import == this->importsTo.end() ? r.offset : import->second, uint32_t(r.info),
                             (r.info >> 32) < names.size() ? std::string_view(names[size_t(r.info >> 32)]) : std::string_view(), uint64_t(r.addend)});
        }
        std::sort(rows[e].begin(), rows[e].end(), [](const Row& x, const Row& y) { return x.place < y.place; });
      }
      if (rows[0].size() != rows[1].size())
        return " how many addresses the dynamic linker relocates;";
      for (size_t i = 0; i < rows[0].size(); ++i)
        if (const Row &x = rows[0][i], &y = rows[1][i];
            x.place != y.place || x.type != y.type || x.name != y.name || (x.addend != y.addend && this->to(x.addend) != y.addend))
        {
          char place[32];
          snprintf(place, sizeof place, "%#llx", (unsigned long long)y.place);
          return std::string(" the address at ") + place + ";";
        }
      return {};
    }

    // Each symbol but the spare ones: its name, what it is and where; a weak global's place is taken into `elsewhere` where it is another
    // one in the second.
    std::string symbols()
    {
      using Table = std::vector<std::pair<std::string, Symbol>>;
      auto read = [](const Executable& e)
      {
        Table all;
        const SectionHeader* table = e.section(".symtab");
        if (!table || table->link >= e.sections.size())
          return all;
        std::string_view texts = e.data(e.sections[table->link]);
        for (uint64_t i = 1; i < table->size / sizeof(Symbol); ++i)
        {
          Symbol symbol = e.at<Symbol>(table->offset + i * sizeof(Symbol));
          std::string name = symbol.name < texts.size() ? texts.data() + symbol.name : "";
          symbol.name = 0;
          if (!name.starts_with("kpp.spare.") && elf::typeOf(symbol) != STT_FILE)
            all.emplace_back(std::move(name), symbol);
        }
        std::sort(all.begin(), all.end(), [](const auto& x, const auto& y)
        {
          return x.first != y.first ? x.first < y.first : memcmp(&x.second, &y.second, sizeof(Symbol)) < 0;
        });
        return all;
      };
      const Table a = read(this->mine), b = read(this->theirs);
      std::string found;
      size_t others = 0;
      std::vector<std::pair<const std::string*, Elsewhere>> globals;
      auto isGlobal = [](const Symbol& s) { return elf::typeOf(s) == STT_OBJECT && bindingOf(s) == STB_WEAK; };
      for (size_t i = 0, k = 0; i < a.size() || k < b.size();)
      {
        const int order = i == a.size() ? 1 : k == b.size() ? -1 : a[i].first.compare(b[k].first);
        if (order == 0 && memcmp(&a[i].second, &b[k].second, sizeof(Symbol)) == 0)
          ++i, ++k;
        else if (order == 0 && isGlobal(a[i].second) && isGlobal(b[k].second) && a[i].second.size == b[k].second.size)
        {
          globals.push_back({&a[i].first, {a[i].second.value, a[i].second.value + a[i].second.size, b[k].second.value}});
          ++i, ++k;
        }
        else if (order < 0 && isGlobal(a[i].second))
        {
          globals.push_back({&a[i].first, {a[i].second.value, a[i].second.value + a[i].second.size, 0}});
          ++i;
        }
        else
        {
          if (++others <= 5)
            found += " the symbol " + (order <= 0 ? a[i].first : b[k].first) + ";";
          i += order <= 0;
          k += order >= 0;
        }
      }
      for (const auto& [name, global] : globals)
        this->elsewhere.push_back(global);
      std::sort(this->elsewhere.begin(), this->elsewhere.end(), [](const Elsewhere& x, const Elsewhere& y) { return x.start < y.start; });
      for (const auto& [name, global] : globals)
        if (global.other)
        {
          Contents x = this->mine.contentsOf(global.start, global.end - global.start), y = this->theirs.contentsOf(global.other, global.end - global.start);
          for (size_t i = 0; i < std::min(x.addresses.size(), y.addresses.size()); ++i)
            if (this->to(uint64_t(x.addresses[i].second)) == uint64_t(y.addresses[i].second))
              x.addresses[i].second = y.addresses[i].second;
          if (x != y)
            found += " what " + *name + " holds;";
        }
      return found;
    }
  };
}

bool ElfLinks::check(const ElfJumps& jumps) const
{
  const std::string linked = this->exe + ".check", file = this->exe + ".check.rsp";
  std::string arguments = this->response;
  const size_t output = arguments.find("\"" + this->exe + "\"");
  if (output == std::string::npos)
    return fprintf(stderr, "kpp: KPP_CHECK_LINK: the linker's arguments name no executable\n"), false;
  arguments.replace(output + 1, this->exe.size(), linked);
  if (FILE* out = fopen(file.c_str(), "wb"))
  {
    fwrite(arguments.data(), 1, arguments.size(), out);
    fclose(out);
  }
  const int exit = host::shell(this->program + " @\"" + file + "\"");
  const std::string found = exit ? " the full link's exit code is " + std::to_string(exit) : Differences(jumps).find(this->exe, linked);
  unlink(linked.c_str());
  unlink(file.c_str());
  if (!found.empty())
    fprintf(stderr, "kpp: KPP_CHECK_LINK: %s is not what a full link gives:%s\n", this->exe.c_str(), found.c_str());
  return found.empty();
}

std::string ElfLinks::stamp(const std::string& path) const
{
  struct stat status;
  if (stat(path.c_str(), &status) != 0)
    return path + "\tmissing\n";
#ifdef __APPLE__
  const struct timespec time = status.st_mtimespec;
#else
  const struct timespec time = status.st_mtim;
#endif
  return path + "\t" + std::to_string(status.st_size) + "\t" + std::to_string(int64_t(time.tv_sec) * 1000000000 + time.tv_nsec) + "\n";
}

ElfLinks::ElfLinks(const std::string& exe, const std::string& program, const std::string& response) : exe(exe), program(program), response(response)
{
  // The arguments as this wrote them: each in quotes on a line of its own.
  std::vector<std::string> words, directories;
  for (size_t at = 0; at < response.size();)
  {
    size_t end = std::min(response.find('\n', at), response.size());
    std::string_view word = std::string_view(response).substr(at, end - at);
    if (word.size() >= 2 && word.front() == '"' && word.back() == '"')
      word = word.substr(1, word.size() - 2);
    words.emplace_back(word);
    at = end + 1;
  }
  this->inputs = std::to_string(NameHash::hash(response.data(), response.size())) + "\n";
  for (const std::string& word : words)
    if (word.starts_with("-L"))
      directories.push_back(word.substr(2));
  for (size_t i = 0; i < words.size(); ++i)
  {
    const std::string& word = words[i];
    if (word == "-o" || word == "-m" || word == "-dynamic-linker" || word == "-soname" || word == "-z")
      ++i;
    else if (word.starts_with("-l")) // (each place it may be: one that comes there is another library)
      for (const std::string& directory : directories)
        for (const char* suffix : {".so", ".a"})
          this->inputs += this->stamp(directory + "/lib" + word.substr(2) + suffix);
    else if (!word.empty() && word[0] != '-')
      this->inputs += this->stamp(word);
  }
}

int ElfLinks::link(const std::function<int()>& full, std::string& why)
{
  ElfJumps jumps;
  if (this->inPlace(jumps, why))
  {
    const char* checked = getenv("KPP_CHECK_LINK");
    return checked && std::string_view(checked) == "1" && !this->check(jumps) ? 1 : 0;
  }
  const int exit = full();
  if (exit == 0)
    this->linked({});
  return exit;
}

// EXE.link.state: the executable's stamp, the jumps in it (`jump PLACE FUNCTION`), the inputs.
bool ElfLinks::inPlace(ElfJumps& jumps, std::string& why)
{
  if (const char* choice = getenv("KPP_LINK_IN_PLACE"); choice && std::string_view(choice) == "0")
    return why = "KPP_LINK_IN_PLACE=0", false;
  const std::string state = this->exe + ".link.state";
  std::string before;
  if (!readFile(state, before))
    return why = "no earlier link's state", false;
  const std::string executable = this->stamp(this->exe);
  if (!before.starts_with(executable))
    return why = "the executable is not the last link's", false;
  size_t start = executable.size();
  while (before.compare(start, 5, "jump ") == 0)
  {
    char* next = before.data() + start + 5;
    const uint64_t place = strtoull(next, &next, 16), function = strtoull(next, &next, 16);
    jumps.emplace_back(place, function);
    start = std::min(before.find('\n', start), before.size() - 1) + 1;
  }
  std::vector<std::string> changed, others;
  for (size_t a = start, b = 0; a < before.size() || b < this->inputs.size();)
  {
    const size_t endA = std::min(before.find('\n', a), before.size()), endB = std::min(this->inputs.find('\n', b), this->inputs.size());
    std::string_view last = std::string_view(before).substr(std::min(a, before.size()), endA - std::min(a, before.size())),
                     now = std::string_view(this->inputs).substr(std::min(b, this->inputs.size()), endB - std::min(b, this->inputs.size()));
    std::string_view path = now.substr(0, now.find('\t'));
    const bool ours = path.starts_with(this->exe) && path.ends_with(".o");
    if (last != now)
    {
      if (!ours || path != last.substr(0, last.find('\t')))
        return why = "other files than the program's objects changed", false;
      changed.emplace_back(path);
    }
    else if (ours)
      others.emplace_back(path);
    a = endA + 1;
    b = endB + 1;
  }
  if (changed.empty())
    return true;
  unlink(state.c_str()); // (written again once the executable is whole)
  if (!linkElfInPlace(this->exe, changed, others, jumps, why))
    return false;
  this->linked(jumps);
  return true;
}

void ElfLinks::linked(const ElfJumps& jumps) const
{
  const std::string state = this->exe + ".link.state";
  std::string text = this->stamp(this->exe);
  char line[64];
  for (auto [place, function] : jumps)
  {
    snprintf(line, sizeof line, "jump %llx %llx\n", (unsigned long long)place, (unsigned long long)function);
    text += line;
  }
  text += this->inputs;
  if (FILE* file = fopen(state.c_str(), "wb"))
  {
    const bool whole = fwrite(text.data(), 1, text.size(), file) == text.size();
    if (fclose(file) != 0 || !whole)
      unlink(state.c_str());
  }
}
#endif
