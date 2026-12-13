// The allocator's self-check (allocator.hpp): each way kpp allocates must hand out the block the
// allocator's own heap would give next.
#include "allocator.hpp"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <mutex>
#include <new>
#include <thread>
#include <vector>

extern "C" void* kppAllocatorNextBlock(size_t size);

namespace allocator
{
  namespace
  {
    constexpr size_t checkSize = 40;

    void* viaMalloc(size_t size)
    {
      return malloc(size);
    }

    void* viaCalloc(size_t size)
    {
      return calloc(1, size);
    }

    void* viaRealloc(size_t size)
    {
      return realloc(nullptr, size);
    }

    void* viaNew(size_t size)
    {
      return ::operator new(size);
    }

    void* viaNewArray(size_t size)
    {
      return ::operator new[](size);
    }

    // The C runtime's own allocation (Windows' UCRT: _malloc_base, not malloc).
    void* viaStrdup(size_t size)
    {
      char text[checkSize];
      memset(text, 'x', size - 1);
      text[size - 1] = 0;
#ifdef _WIN32
      return _strdup(text);
#else
      return strdup(text);
#endif
    }

    void releaseFree(void* block)
    {
      free(block);
    }

    void releaseDelete(void* block)
    {
      ::operator delete(block);
    }

    void releaseDeleteArray(void* block)
    {
      ::operator delete[](block);
    }

    struct Way
    {
      const char* name;
      void* (*allocate)(size_t);
      void (*release)(void*);
    };
  }

  std::string check()
  {
#if defined(__APPLE__)
    return ""; // (macOS's own malloc, which kppAllocatorName says)
#endif
    // Called through volatile pointers, so the compiler cannot take them for the allocation functions
    // it knows and decide a fresh block's comparison itself.
    static const Way ways[] = {{"malloc", viaMalloc, releaseFree},
                               {"calloc", viaCalloc, releaseFree},
                               {"realloc", viaRealloc, releaseFree},
                               {"operator new", viaNew, releaseDelete},
                               {"operator new[]", viaNewArray, releaseDeleteArray},
                               {"the C runtime's strdup", viaStrdup, releaseFree}};
    std::string problems;
    for (const Way& way : ways)
    {
      void* (*volatile allocate)(size_t) = way.allocate;
      void (*volatile release)(void*) = way.release;
      void* expected = kppAllocatorNextBlock(checkSize);
      void* got = allocate(checkSize);
      if (!expected || got != expected)
        problems += std::string(problems.empty() ? "" : ", ") + way.name;
      release(got);
    }
    return problems.empty() ? "" : problems + " did not allocate from " + name();
  }

  std::string trimCheck()
  {
#if defined(__APPLE__)
    return "";
#else
    // Small, medium, large (whole spans) and huge (mapped alone) blocks.
    static const size_t sizes[] = {24, 160, 4000, 30000, 70000, 300000, size_t(5) << 20};
    struct Block
    {
      unsigned char* bytes;
      size_t size;
    };
    constexpr unsigned rounds = 30, workers = 8, blocksEach = 300;
    std::mutex mutex;
    std::vector<Block> handed; // freed by another thread than made them, many after their maker ended
    std::atomic<bool> stop{false};
    std::atomic<size_t> wrong{0};
    auto release = [&](Block block)
    {
      unsigned char mark = static_cast<unsigned char>(block.size * 31);
      if (block.bytes[0] != mark || block.bytes[block.size - 1] != mark)
        ++wrong;
      free(block.bytes);
    };
    auto work = [&](unsigned seed)
    {
      for (unsigned i = 0; i < blocksEach; ++i)
      {
        seed = seed * 1664525u + 1013904223u;
        size_t size = sizes[(seed >> 16) % std::size(sizes)];
        Block made{static_cast<unsigned char*>(malloc(size)), size};
        made.bytes[0] = made.bytes[size - 1] = static_cast<unsigned char>(size * 31);
        Block taken{nullptr, 0};
        {
          std::lock_guard lock(mutex);
          handed.push_back(made);
          if (handed.size() > 64)
          {
            size_t at = (seed >> 8) % handed.size();
            taken = handed[at];
            handed[at] = handed.back();
            handed.pop_back();
          }
        }
        if (taken.bytes)
          release(taken);
      }
    };
    std::thread trimmer([&]
    {
      while (!stop)
        kppAllocatorTrim(0);
    });
    for (unsigned round = 0; round < rounds; ++round)
    {
      std::vector<std::thread> threads;
      for (unsigned w = 0; w < workers; ++w)
        threads.emplace_back(work, round * workers + w + 1);
      for (std::thread& thread : threads)
        thread.join();
    }
    stop = true;
    trimmer.join();
    for (Block block : handed)
      release(block);
    handed = {};
    if (wrong)
      return "a block's bytes changed while the allocator's free memory was given back";
    // Everything the ended threads made is free now.
    if (!kppAllocatorTrim(0))
      return "the allocator gave no memory back after every block was freed";
    return "";
#endif
  }
}
