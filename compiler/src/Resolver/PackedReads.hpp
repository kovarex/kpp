#pragma once
// Part of the resolver: GlobalScopeImpl.hpp includes it.

// A use as one number: the address, aligned to 8, twice, so that its low 4 bits are free for the kind (USE_ReportedError's is 15).
inline uint64_t packedUse(uint8_t kind, const void* what)
{
  return uint64_t(reinterpret_cast<uintptr_t>(what)) << 1 | (kind == USE_ReportedError ? 15 : kind);
}
inline std::pair<uint8_t, const void*> unpackedUse(uint64_t use)
{
  const uint8_t kind = use & 15;
  return {kind == 15 ? uint8_t(USE_ReportedError) : kind, reinterpret_cast<const void*>(uintptr_t(use >> 4 << 3))};
}

// The reads as they are recorded: a name many times, in any order.
struct DependencyList
{
  bool empty() const { return names.empty() && uses.empty(); }
  void tidy()
  {
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    std::sort(uses.begin(), uses.end());
    uses.erase(std::unique(uses.begin(), uses.end()), uses.end());
  }
  // Takes other's in, both tidy. True: it had them all.
  bool takesIn(const DependencyList& other)
  {
    if (std::includes(names.begin(), names.end(), other.names.begin(), other.names.end()) &&
        std::includes(uses.begin(), uses.end(), other.uses.begin(), other.uses.end()))
      return true;
    names.insert(names.end(), other.names.begin(), other.names.end());
    uses.insert(uses.end(), other.uses.begin(), other.uses.end());
    tidy();
    return false;
  }

  std::vector<RecordedName> names;
  std::vector<uint64_t> uses; // (packedUse)
};

// The reads of a unit as a compile server keeps them: names, then uses, in one block of memory, each number as its difference from the
// one before it, in bytes of 7 bits: 2 to 3 bytes an entry. Until 2026-12-30 they were two vectors, of 8 and of 16 bytes an entry, with
// what was read twice: 300 MB in a program of 4,600 files, 11.6 GB of the server's 40 in one of 8,000.
class PackedReads
{
  // A number of 7 bits a byte, the lowest first, each byte but the last with the bit above them.
  static uint64_t read(const unsigned char*& at)
  {
    uint64_t v = *at & 127;
    for (unsigned shift = 7; *at++ >= 128; shift += 7)
      v |= uint64_t(*at & 127) << shift;
    return v;
  }
  static unsigned char* write(unsigned char* at, uint64_t v)
  {
    for (; v >= 128; v >>= 7)
      *at++ = static_cast<unsigned char>(v | 128);
    *at++ = static_cast<unsigned char>(v);
    return at;
  }
  static size_t bytesOf(uint64_t v) { return (size_t(std::bit_width(v | 1)) + 6) / 7; }
  // A difference that may be negative (uses kept in the order they were read) as a number that is small where it is.
  static uint64_t folded(uint64_t difference) { return difference << 1 ^ (0 - (difference >> 63)); }
  static uint64_t unfolded(uint64_t v) { return v >> 1 ^ (0 - (v & 1)); }

  template<bool NAMES>
  struct Run
  {
    struct Iterator
    {
      auto operator*() const
      {
        if constexpr (NAMES)
          return RecordedName(value);
        else
          return unpackedUse(value);
      }
      Iterator& operator++()
      {
        if (at == end)
          more = false;
        else
          value += NAMES ? read(at) : unfolded(read(at));
        return *this;
      }
      bool operator==(std::default_sentinel_t) const { return !more; }

      const unsigned char* at = nullptr;
      const unsigned char* end = nullptr;
      uint64_t value = 0;
      bool more = true;
    };
    Iterator begin() const { return ++Iterator{from, to}; }
    std::default_sentinel_t end() const { return {}; }
    size_t size() const { return size_t(std::count_if(from, to, [](unsigned char b) { return b < 128; })); }

    const unsigned char* from = nullptr;
    const unsigned char* to = nullptr;
  };

public:
  PackedReads() = default;
  // names: sorted, each once. uses (packedUse): kept in their order.
  PackedReads(const std::vector<RecordedName>& names, const std::vector<uint64_t>& uses)
  {
    if (names.empty() && uses.empty())
      return;
    auto each = [&](const auto& ofNames, const auto& ofUses)
    {
      uint64_t last = 0;
      for (RecordedName n : names)
        ofNames(n - std::exchange(last, n));
      last = 0;
      for (uint64_t u : uses)
        ofUses(folded(u - std::exchange(last, u)));
    };
    size_t nameBytes = 0, useBytes = 0;
    each([&](uint64_t v) { nameBytes += bytesOf(v); }, [&](uint64_t v) { useBytes += bytesOf(v); });
    block.reset(new unsigned char[bytesOf(nameBytes) + bytesOf(useBytes) + nameBytes + useBytes]);
    unsigned char* at = write(write(block.get(), nameBytes), useBytes);
    each([&](uint64_t v) { at = write(at, v); }, [&](uint64_t v) { at = write(at, v); });
  }

  bool empty() const { return !block; }
  Run<true> names() const
  {
    const auto [from, uses, end] = runs();
    return {from, uses};
  }
  // (a pair of the kind and what, as recordUse takes them)
  Run<false> uses() const
  {
    const auto [from, uses, end] = runs();
    return {uses, end};
  }
  DependencyList unpacked() const
  {
    DependencyList out;
    for (RecordedName n : names())
      out.names.push_back(n);
    const Run<false> packed = uses();
    for (auto use = packed.begin(); use != std::default_sentinel; ++use)
      out.uses.push_back(use.value);
    return out;
  }
  // An address that no other list has while this one is kept (none: it is empty).
  const void* place() const { return block.get(); }

private:
  std::array<const unsigned char*, 3> runs() const
  {
    if (!block)
      return {};
    const unsigned char* at = block.get();
    const size_t nameBytes = size_t(read(at)), useBytes = size_t(read(at));
    return {at, at + nameBytes, at + nameBytes + useBytes};
  }

  std::unique_ptr<unsigned char[]> block;
};
