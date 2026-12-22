#pragma once
// The object of an edited file, laid out so that its next versions keep their places: what a link in place
// (elfinplace.hpp) needs to write one over the other in an executable.
#include "elfobject.hpp"

namespace elf
{
  // The section of a placed object that says how it is laid out, which no link takes (SHF_EXCLUDE): a Places, its slots,
  // their names.
  constexpr std::string_view placesSection = ".kpp.places";

  // The kinds of section a placed object has one of each, in their order in it from section 1 on. A slot of the other two kinds
  // is a whole section of the object, by its name.
  enum class Kind : uint32_t
  {
    Code,      // .text
    Constants, // .rodata
    Relocated, // .data.rel.ro
    Data,      // .data
    Zeroed,    // .bss
    Handlers,  // .gcc_except_table
    Whole,     // .tdata, .tbss, .init_array: as they come
    Debug,     // .debug_*
    Routine    // (no section: the personality routine that the unwind records name)
  };
  constexpr size_t placedKinds = 6;

  // A function's place, a named global's, or a whole section's: at bytes into its kind's section, with room for `room` bytes.
  struct Slot
  {
    Kind kind;
    uint32_t name; // where its name starts in the names, and its length (0: its function has another place now)
    uint32_t nameSize;
    uint32_t alignment; // (0: another name of the place of the slot before it)
    uint64_t at;
    uint64_t room;
  };

  struct Places
  {
    static constexpr uint32_t current = 2;
    uint32_t version = current;
    uint32_t slots = 0;
    uint32_t record = 0;  // the bytes of each function's unwind record,
    uint32_t records = 0; // and how many there are: one for each Code slot, by their order, then the spare ones
    uint32_t handlers = 0; // whether the records name a personality routine
    uint32_t spares = 0;  // symbols no code names, for the names an edit adds
    uint64_t size[placedKinds]{};   // each kind's section
    uint64_t fixed[placedKinds]{};  // where its slots end: after them comes what only the object itself refers to
    uint32_t pointers[placedKinds]{}; // the addresses in it that the dynamic linker relocates, those of no use included
  };
}

// The room that a placed object has beyond what is in it.
enum class ElfRoom
{
  None,  // a program piece of a build from scratch: edits take functions out of it
  Some,  // a piece of instances of one: edits add a few to some of them
  Edits, // an object that an edit changed
  File   // an empty one, for the functions of a file that will be edited
};

// What is private to a file has the file's tag in its symbols (`inflate.kpp@3f0c9a12::helper(int32)`), and a linker takes what follows an
// '@' for a symbol's version: ld.lld names them all `inflate.kpp` in an executable. The object's symbols with a '$' in its place.
void nameElfSymbolsWhole(std::string& object);

// The code, data, symbols and debug information of object, a module of an unoptimized build for x86-64 whose functions and
// globals are each in a section of their own, as one object in `placed` with one section of each kind:
// - each function and each named global is where it was in `earlier`, the last object placed for the same file (empty: none),
//   while it fits there; what is new, and a function that outgrew its place, takes the room left for it, and what only the
//   object itself refers to (literals, the handlers' tables) is laid out again behind them;
// - its sections have the sizes they had in `earlier`. Where something has no place left everything gets a new one, with
//   `room` for more: `kept` says which it was.
// - a hidden symbol at the start of each section, whose name has the module and a hash of all the sizes (placeName), says in an
//   executable where the section went, and that an object of the same sizes was linked there.
// False, with why it cannot be laid out so: it is linked as it is.
bool placeElfObject(std::string_view object, std::string_view earlier, unsigned module, ElfRoom room, std::string& placed, bool& kept, std::string& why);
