#pragma once

// kpp's allocator (allocator.c, docs/build.md "The allocator"): rpmalloc, malloc for the whole
// process on every host, and its self-check, which kpp --version reports.

#include <string>

extern "C" const char* kppAllocatorName(void);
extern "C" size_t kppAllocatorTrim(size_t keepBytes);

namespace allocator
{
  // The allocator kpp is built with ("rpmalloc 1.4.5").
  inline const char* name()
  {
    return kppAllocatorName();
  }

  // Empty when every way kpp allocates (malloc, calloc, realloc, operator new and new[], the C
  // runtime's strdup) got its block from the allocator, on this thread; else which did not. A link
  // that took the C runtime's malloc again (a link order changed) fails it.
  std::string check();

  // Gives back to the system the free memory the allocator keeps for threads that ended, but `keepBytes` of
  // it; the bytes given back. For a process that waits: the next work maps them again.
  inline size_t trim(size_t keepBytes)
  {
    return kppAllocatorTrim(keepBytes);
  }

  // Empty when trim, called again and again beside threads that allocate, free each other's blocks and end,
  // left every block's bytes as they were, and gave memory back once all were freed; else what went wrong.
  // kpp --version runs it when KPP_ALLOCATOR_TRIM_TEST is 1 (tests/servers.ps1).
  std::string trimCheck();
}
