// A table of names to entries for kir's reader and module: open addressing with NameHash (the names point into the
// module's text or arena). clear() starts a new generation, so a function's table is emptied in no time.
#pragma once

#include "../NameHash.hpp"
#include "Kir.hpp"
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vector>

namespace kir
{
  template<typename Entry>
  class NameTable
  {
  public:
    Entry* find(std::string_view name, uint64_t hash)
    {
      if (slots.empty())
        return nullptr;
      for (size_t i = size_t(hash) & mask;; i = (i + 1) & mask)
      {
        Slot& slot = slots[i];
        if (slot.generation != generation)
          return nullptr;
        if (slot.hash == hash && slot.length == name.size() && memcmp(slot.name, name.data(), name.size()) == 0)
          return &slot.entry;
      }
    }

    // The entry of `name`; a new one (value-initialized) where it had none, which `made` says.
    Entry& insert(std::string_view name, uint64_t hash, bool& made)
    {
      if ((count + 1) * 4 > slots.size() * 3)
        grow();
      for (size_t i = size_t(hash) & mask;; i = (i + 1) & mask)
      {
        Slot& slot = slots[i];
        if (slot.generation != generation)
        {
          slot.name = name.data();
          slot.length = uint32_t(name.size());
          slot.hash = hash;
          slot.generation = generation;
          slot.entry = Entry();
          count++;
          made = true;
          return slot.entry;
        }
        if (slot.hash == hash && slot.length == name.size() && memcmp(slot.name, name.data(), name.size()) == 0)
        {
          made = false;
          return slot.entry;
        }
      }
    }

    void clear()
    {
      count = 0;
      if (++generation != 0)
        return;
      for (Slot& slot : slots)
        slot.generation = 0;
      generation = 1;
    }

    size_t size() const { return count; }

    template<typename Visit>
    void forEach(Visit visit)
    {
      for (Slot& slot : slots)
        if (slot.generation == generation)
          visit(std::string_view(slot.name, slot.length), slot.entry);
    }

  private:
    struct Slot
    {
      const char* name = nullptr;
      uint32_t length = 0;
      uint32_t generation = 0;
      uint64_t hash = 0;
      Entry entry{};
    };

    void grow()
    {
      std::vector<Slot> old = std::move(slots);
      slots.assign(old.empty() ? 64 : old.size() * 2, Slot());
      mask = slots.size() - 1;
      uint32_t oldGeneration = generation;
      generation = 1;
      for (Slot& slot : old)
        if (slot.generation == oldGeneration)
          for (size_t i = size_t(slot.hash) & mask;; i = (i + 1) & mask)
            if (slots[i].generation != generation)
            {
              slots[i] = std::move(slot);
              slots[i].generation = generation;
              break;
            }
    }

    std::vector<Slot> slots;
    size_t mask = 0;
    size_t count = 0;
    uint32_t generation = 1;
  };

  // The module's global values by name (Module::names).
  struct Module::Names
  {
    NameTable<GlobalValue*> globals;
  };
}
