#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>

// Interns identifier spellings to dense ids, safe to call from many threads at once.
class SymbolTable
{
public:
  SymbolTable();
  ~SymbolTable();
  uint32_t intern(std::string_view name);
  std::string_view name(uint32_t id) const;
  // The id of a name that was interned, UINT32_MAX for any other.
  uint32_t find(std::string_view name) const;
  // Every id that was handed out is below it. (While other threads intern, the last ones' names may not be written yet: who goes
  // through all names does it when no thread interns.)
  size_t size() const;

private:
  struct Impl;
  Impl* impl;
};
