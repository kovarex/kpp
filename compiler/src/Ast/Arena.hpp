#pragma once
// The arena a file's syntax tree lives in (Node.hpp includes it).

class Arena
{
public:
  // Sizes the first chunk so that a typical file needs exactly one allocation. Many small
  // allocations of a fixed large chunk size serialise on the OS page allocator. The chunks after a
  // reserved one are an eighth of it, at least 16 KB: what overflows an estimate is mostly a little.
  void reserve(size_t bytes)
  {
    if (capacity == 0 && bytes > 0)
    {
      bytes = fitted(bytes);
      chunks.emplace_back(new char[bytes]);
      base = chunks.back().get();
      capacity = bytes;
      pos = 0;
      nextChunk = std::max<size_t>(bytes / 8, 16 << 10);
    }
  }
  void* allocate(size_t size, size_t align)
  {
    size_t aligned = (pos + align - 1) & ~(align - 1);
    if (aligned + size > capacity)
    {
      size_t chunk = fitted(std::max<size_t>(size + align, nextChunk));
      chunks.emplace_back(new char[chunk]); // Not value-initialised: no 1 MB memset per chunk.
      base = chunks.back().get();
      capacity = chunk;
      pos = 0;
      aligned = (reinterpret_cast<uintptr_t>(base) + align - 1) & ~(align - 1);
      aligned -= reinterpret_cast<uintptr_t>(base);
    }
    void* result = base + aligned;
    pos = aligned + size;
    bytes += size;
    return result;
  }
  template<typename T, typename... Args>
  T* make(Args&&... args)
  {
    return new (allocate(sizeof(T), alignof(T))) T(std::forward<Args>(args)...);
  }
  template<typename T>
  T* array(const T* src, size_t count)
  {
    if (count == 0)
      return nullptr;
    T* result = static_cast<T*>(allocate(sizeof(T) * count, alignof(T)));
    for (size_t i = 0; i < count; ++i)
      new (result + i) T(src[i]);
    return result;
  }
  size_t bytesAllocated() const { return bytes; }

private:
  // The allocator gives a block over about 32 KB whole 64 KB spans, less a header: a chunk of
  // exactly 64 KB would take two. A chunk fills the spans it takes.
  static constexpr size_t SPAN = 64 << 10;
  static constexpr size_t SPAN_HEADER = 128;
  static constexpr size_t DEFAULT_CHUNK = SPAN - SPAN_HEADER;

  static size_t fitted(size_t size)
  {
    if (size < SPAN / 2)
      return size;
    return (size + SPAN_HEADER + SPAN - 1) / SPAN * SPAN - SPAN_HEADER;
  }

  std::vector<std::unique_ptr<char[]>> chunks;
  char* base = nullptr;
  size_t capacity = 0;
  size_t pos = 0;
  size_t bytes = 0;
  size_t nextChunk = DEFAULT_CHUNK;
};
