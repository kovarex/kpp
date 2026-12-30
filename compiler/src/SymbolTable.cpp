#include "SymbolTable.hpp"
#include "NameHash.hpp"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

struct SymbolTable::Impl
{
  static constexpr uint32_t shardCount = 256;
  // A shard's names by their hash, found without a lock: open addressing, each slot set once, to the name's id plus one under
  // the upper half of its hash, which also says where the search for a name begins. A full table is replaced by one of twice
  // the size that holds the same names; the old one stays for the readers still in it. Until 2026-12-31 a reader-writer lock
  // was taken for each name that the lexer met: the threads waited for one another, and four fifths of the lexer's time went
  // into it.
  struct Slots
  {
    explicit Slots(size_t size) : mask(size - 1), at(new std::atomic<uint64_t>[size]())
    {
    }

    size_t mask;
    std::unique_ptr<std::atomic<uint64_t>[]> at;
  };
  struct alignas(64) Shard
  {
    std::atomic<const Slots*> slots{nullptr};
    alignas(64) std::mutex mutex; // (the writers', for all that follows)
    std::vector<std::unique_ptr<Slots>> tables; // the current one last
    size_t count = 0;
    // The names' texts, in chunks that stay where they are: 1 KB first, then twice as much each time, up to 64 KB.
    std::vector<std::unique_ptr<char[]>> chunks;
    char* chunkPos = nullptr;
    char* chunkEnd = nullptr;

    std::string_view store(std::string_view s)
    {
      if (s.empty())
        return {};
      if (size_t(chunkEnd - chunkPos) < s.size())
      {
        const size_t size = std::max(size_t(1024) << std::min<size_t>(chunks.size(), 6), s.size());
        chunks.push_back(std::make_unique<char[]>(size));
        chunkPos = chunks.back().get();
        chunkEnd = chunkPos + size;
      }
      memcpy(chunkPos, s.data(), s.size());
      std::string_view result(chunkPos, s.size());
      chunkPos += s.size();
      return result;
    }
    void place(uint32_t tag, uint32_t id)
    {
      auto put = [](const Slots& in, uint64_t slot)
      {
        size_t i = size_t(slot >> 32) & in.mask;
        while (in.at[i].load(std::memory_order_relaxed))
          i = (i + 1) & in.mask;
        in.at[i].store(slot, std::memory_order_release);
      };
      const Slots* in = slots.load(std::memory_order_relaxed);
      if (!in || (count + 1) * 3 > (in->mask + 1) * 2)
      {
        auto bigger = std::make_unique<Slots>(in ? (in->mask + 1) * 2 : 32);
        for (size_t i = 0; in && i <= in->mask; ++i)
          if (const uint64_t slot = in->at[i].load(std::memory_order_relaxed))
            put(*bigger, slot);
        tables.push_back(std::move(bigger));
        in = tables.back().get();
        slots.store(in, std::memory_order_release);
      }
      put(*in, uint64_t(tag) << 32 | (id + 1));
      ++count;
    }
  };
  // id -> name, in blocks that never move, so that name() reads without a lock (it is asked for
  // all the time on every thread; under a mutex it serialised the parallel front end). An id is
  // handed out only after its entry is written (through its slot), so a reader holding an id sees it.
  static constexpr uint32_t blockBits = 12, blockSize = 1u << blockBits, maxBlocks = 1u << 12;

  ~Impl()
  {
    for (auto& b : blocks)
      delete[] b.load();
  }

  std::string_view nameOf(uint32_t id) const { return blocks[id >> blockBits].load(std::memory_order_acquire)[id & (blockSize - 1)]; }
  void write(uint32_t id, std::string_view text)
  {
    std::atomic<std::string_view*>& block = blocks[id >> blockBits];
    std::string_view* at = block.load(std::memory_order_acquire);
    if (!at)
    {
      std::lock_guard lock(blocksMutex);
      at = block.load(std::memory_order_relaxed);
      if (!at)
        block.store(at = new std::string_view[blockSize], std::memory_order_release);
    }
    at[id & (blockSize - 1)] = text;
  }
  // (UINT32_MAX: not there)
  uint32_t find(const Shard& shard, uint32_t tag, std::string_view text) const
  {
    const Slots* in = shard.slots.load(std::memory_order_acquire);
    if (!in)
      return UINT32_MAX;
    for (size_t i = tag & in->mask;; i = (i + 1) & in->mask)
    {
      const uint64_t slot = in->at[i].load(std::memory_order_acquire);
      if (!slot)
        return UINT32_MAX;
      if (uint32_t(slot >> 32) == tag && nameOf(uint32_t(slot) - 1) == text)
        return uint32_t(slot) - 1;
    }
  }

  Shard shards[shardCount];
  std::mutex blocksMutex; // (to make a block)
  std::atomic<std::string_view*> blocks[maxBlocks] = {};
  std::atomic<uint32_t> count{0};
};

SymbolTable::SymbolTable() : impl(new Impl) {}
SymbolTable::~SymbolTable() { delete impl; }

uint32_t SymbolTable::intern(std::string_view name)
{
  const uint64_t hash = NameHash::hash(name.data(), name.size());
  const uint32_t tag = uint32_t(hash >> 32);
  Impl::Shard& shard = impl->shards[hash % Impl::shardCount];
  if (const uint32_t id = impl->find(shard, tag, name); id != UINT32_MAX)
    return id;
  std::lock_guard lock(shard.mutex);
  if (const uint32_t id = impl->find(shard, tag, name); id != UINT32_MAX)
    return id;
  const std::string_view stored = shard.store(name);
  const uint32_t id = impl->count.fetch_add(1, std::memory_order_relaxed);
  if (id >= Impl::blockSize * Impl::maxBlocks)
  {
    fprintf(stderr, "too many distinct identifiers (%u)\n", id);
    abort();
  }
  impl->write(id, stored);
  shard.place(tag, id);
  return id;
}

uint32_t SymbolTable::find(std::string_view name) const
{
  const uint64_t hash = NameHash::hash(name.data(), name.size());
  return impl->find(impl->shards[hash % Impl::shardCount], uint32_t(hash >> 32), name);
}

std::string_view SymbolTable::name(uint32_t id) const
{
  if (id == UINT32_MAX)
    return "?"; // (no symbol, an operator's or a conversion function's name part: no name is spelled so)
  return impl->nameOf(id);
}

size_t SymbolTable::size() const
{
  return impl->count.load(std::memory_order_acquire);
}
