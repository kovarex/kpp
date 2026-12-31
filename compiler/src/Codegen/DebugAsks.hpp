#pragma once
// Part of codegen: CodegenShared.hpp includes it inside namespace codegen.

// The placeholders that the emitters asked for in a build (Emitter::debugType, debugObjectPointer and debugFileNode), each by the type,
// the class or the file that it stands for: an emitter asking for one the first time takes the text that another one was given, without
// the type's spelling, its hash and the look at the node. Until 2026-12-31 each of the 32 emitters did all that once for each type that a
// variable of its functions has: 1.4% of the CPU time of a clean debug build. In shards, each under a lock of its own and of one
// generation of builds (Shared::debugGeneration). A text stays where it is until the next generation, or clear.
struct DebugAsks
{
  struct Shard
  {
    SpinMutex mutex;
    uint32_t generation = UINT32_MAX;
    std::unordered_map<const void*, std::string> asked;
  };
  Shard& shardOf(const void* what) { return shards[(uint64_t(reinterpret_cast<uintptr_t>(what)) * 0x9E3779B97F4A7C15ull) >> 58]; }
  // Null where no emitter was given one in this generation yet.
  const std::string* find(const void* what, uint32_t generation)
  {
    Shard& s = shardOf(what);
    std::lock_guard lock(s.mutex);
    if (s.generation != generation)
      return nullptr;
    auto it = s.asked.find(what);
    return it == s.asked.end() ? nullptr : &it->second;
  }
  const std::string* keep(const void* what, uint32_t generation, std::string placeholder)
  {
    Shard& s = shardOf(what);
    std::lock_guard lock(s.mutex);
    if (s.generation != generation)
    {
      s.asked.clear();
      s.generation = generation;
    }
    return &s.asked.try_emplace(what, std::move(placeholder)).first->second;
  }
  void clear()
  {
    for (Shard& s : shards)
    {
      std::lock_guard lock(s.mutex);
      std::unordered_map<const void*, std::string>().swap(s.asked);
    }
  }

  Shard shards[64];
};
