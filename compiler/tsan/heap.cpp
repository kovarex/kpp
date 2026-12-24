// The heap of a Windows program for ThreadSanitizer's runtime. The blocks are the system's; the runtime is told of each,
// and its record of one lies in the meta shadow of the block's first bytes. A block C code gets or frees stays unknown.
#include "sanitizer_common/sanitizer_common.h"
#include "shadow.h"
#include "threads.h"

#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

// (after the runtime's headers, whose MoveMemory it would rename)
#define WIN32_LEAN_AND_MEAN
#define NOGDI
#include <windows.h>

namespace __tsan
{
// Up to here a block's meta shadow is read whole; a larger one's parts that are not committed, which reading would commit,
// are asked for first.
static constexpr uptr SMALL_BLOCK = 256 << 10;

static uptr metaAddress(uptr address) { return reinterpret_cast<uptr>(MemToMeta(address)); }

// A block's address of a cell of its meta shadow.
static uptr addressOfMeta(uptr block, uptr meta) { return block + (meta - metaAddress(block)) / kMetaShadowSize * kMetaShadowCell; }

static bool hasObjects(uptr begin, uptr end)
{
  for (const u32* meta = reinterpret_cast<const u32*>(begin); meta < reinterpret_cast<const u32*>(end); ++meta)
    if (*meta)
      return true;
  return false;
}

// Forgets what lies in the block: its record, and the locks and atomic variables the program had in it.
static void forgetObjects(ThreadState* thr, uptr block, uptr size)
{
  const uptr begin = metaAddress(block);
  const uptr end = begin + RoundUpTo(Max<uptr>(size, 1), kMetaShadowCell) / kMetaShadowCell * kMetaShadowSize;
  auto forget = [&](uptr from, uptr to)
  {
    if (!hasObjects(from, to))
      return;
    SlotLocker locker(thr);
    ctx->metamap.FreeRange(thr->proc(), addressOfMeta(block, from), (to - from) / kMetaShadowSize * kMetaShadowCell, true);
  };
  if (size <= SMALL_BLOCK)
    return forget(begin, end);
  uptr from;
  uptr to;
  for (uptr at = begin; nextCommitted(at, end, &from, &to); at = to)
    forget(from, to);
}

// The program sees the last error the C library left, not the runtime's.
struct LastError
{
  DWORD error = GetLastError();

  ~LastError() { SetLastError(this->error); }
};

// What a wrapper of the heap's functions does for its thread. (inlined: a report's frame is the wrapper's)
class HeapScope : private LastError, public WrapperScope
{
public:
  static constexpr uptr UNKNOWN_SIZE = 0; // (malloc's block of nothing has 1 byte)

  using WrapperScope::WrapperScope;

  ALWAYS_INLINE void* allocated(void* pointer, uptr size)
  {
    this->error = GetLastError();
    const uptr block = reinterpret_cast<uptr>(pointer);
    if (!pointer || !this->isRecorded(block, size))
      return pointer;
    // (what a block here had that was freed by C code)
    forgetObjects(this->thr, block, size);
    OnUserAlloc(this->thr, StackTrace::GetCurrentPc(), block, size, true);
    return pointer;
  }

  // Before the block is the system's again: another thread may get it at once. usable: its size to the C library.
  ALWAYS_INLINE void freed(void* pointer, uptr usable)
  {
    const uptr block = reinterpret_cast<uptr>(pointer);
    if (!this->isRecorded(block, usable))
      return;
    const MBlock* record = ctx->metamap.GetBlock(block);
    if (!record)
      return;
    const uptr size = record->siz;
    // Another size is another block's: C code freed the one recorded, and C code got this one.
    if (usable == UNKNOWN_SIZE || usable == Max<uptr>(size, 1))
    {
      SlotLocker locker(this->thr);
      MemoryRangeFreed(this->thr, StackTrace::GetCurrentPc(), block, size);
    }
    // (last: a report of this free names the block)
    forgetObjects(this->thr, block, size);
  }

  // Ends the C library's part, whose last error is the program's.
  void done() { this->error = GetLastError(); }

private:
  bool isRecorded(uptr block, uptr size) const
  {
    return this->thr->is_inited && !this->thr->ignore_interceptors && !IsOutsideLayout(block) && !IsOutsideLayout(block + size);
  }
};

// A report asks here for the block an address is in. Reports are rare and allocations are not, so nothing but the meta
// shadow is kept: the block is the last one that begins before the address, in the same reservation of memory.
MBlock* JavaHeapBlock(uptr address, uptr* start)
{
  MEMORY_BASIC_INFORMATION region;
  if (IsOutsideLayout(address) || !VirtualQuery(reinterpret_cast<void*>(address), &region, sizeof(region)) || region.State != MEM_COMMIT)
    return nullptr;
  const uptr lowest = reinterpret_cast<uptr>(region.AllocationBase);
  const uptr end = metaAddress(address) + kMetaShadowSize;
  MBlock* found = nullptr;
  uptr from;
  uptr to;
  for (uptr at = metaAddress(lowest); nextCommitted(at, end, &from, &to); at = to)
    for (uptr meta = to; meta > from;)
    {
      meta -= kMetaShadowSize;
      if (*reinterpret_cast<const u32*>(meta) == 0)
        continue;
      const uptr block = addressOfMeta(lowest, meta);
      if (MBlock* record = ctx->metamap.GetBlock(block))
      {
        found = record;
        *start = block;
        break;
      }
    }
  return found && address < *start + Max<uptr>(found->siz, 1) ? found : nullptr;
}
}

using namespace __tsan;

template<typename Char>
static ALWAYS_INLINE Char* duplicate(HeapScope& scope, const Char* text, uptr length)
{
  const uptr size = (length + 1) * sizeof(Char);
  auto* copy = static_cast<Char*>(malloc(size));
  scope.allocated(copy, size);
  if (!copy)
    return nullptr;
  if (scope.thr->is_inited && !scope.thr->ignore_interceptors)
    MemoryAccessRange(scope.thr, StackTrace::GetCurrentPc(), reinterpret_cast<uptr>(text), size, false);
  __builtin_memcpy(copy, text, size);
  return copy;
}

extern "C"
{
SANITIZER_INTERFACE_ATTRIBUTE void* kpp_tsan_malloc(size_t size)
{
  HeapScope scope(GET_CALLER_PC());
  return scope.allocated(malloc(size), size);
}

SANITIZER_INTERFACE_ATTRIBUTE void* kpp_tsan_calloc(size_t count, size_t size)
{
  HeapScope scope(GET_CALLER_PC());
  return scope.allocated(calloc(count, size), count * size); // (a product that overflows is a failure, a null)
}

SANITIZER_INTERFACE_ATTRIBUTE void kpp_tsan_free(void* block)
{
  if (!block)
    return;
  HeapScope scope(GET_CALLER_PC());
  scope.freed(block, _msize(block));
  free(block);
  scope.done();
}

// Always moves: in the C library's own the old block could be another thread's before the runtime knows it is freed.
SANITIZER_INTERFACE_ATTRIBUTE void* kpp_tsan_realloc(void* block, size_t size)
{
  HeapScope scope(GET_CALLER_PC());
  if (!block)
    return scope.allocated(malloc(size), size);
  const size_t usable = _msize(block);
  void* moved = nullptr;
  if (size)
  {
    moved = scope.allocated(malloc(size), size);
    if (!moved)
      return nullptr;
    __builtin_memcpy(moved, block, Min(usable, size));
  }
  scope.freed(block, usable);
  free(block);
  scope.done();
  return moved;
}

SANITIZER_INTERFACE_ATTRIBUTE void* kpp_tsan__aligned_malloc(size_t size, size_t alignment)
{
  HeapScope scope(GET_CALLER_PC());
  return scope.allocated(_aligned_malloc(size, alignment), size);
}

SANITIZER_INTERFACE_ATTRIBUTE void kpp_tsan__aligned_free(void* block)
{
  if (!block)
    return;
  HeapScope scope(GET_CALLER_PC());
  scope.freed(block, HeapScope::UNKNOWN_SIZE); // (the C library asks for the alignment to tell it)
  _aligned_free(block);
  scope.done();
}

SANITIZER_INTERFACE_ATTRIBUTE void* kpp_tsan__aligned_realloc(void* block, size_t size, size_t alignment)
{
  HeapScope scope(GET_CALLER_PC());
  if (!block)
    return scope.allocated(_aligned_malloc(size, alignment), size);
  void* moved = nullptr;
  if (size)
  {
    moved = scope.allocated(_aligned_malloc(size, alignment), size);
    if (!moved)
      return nullptr;
    __builtin_memcpy(moved, block, Min<uptr>(_aligned_msize(block, alignment, 0), size));
  }
  scope.freed(block, HeapScope::UNKNOWN_SIZE);
  _aligned_free(block);
  scope.done();
  return moved;
}

SANITIZER_INTERFACE_ATTRIBUTE char* kpp_tsan__strdup(const char* text)
{
  HeapScope scope(GET_CALLER_PC());
  return text ? duplicate(scope, text, strlen(text)) : nullptr;
}

SANITIZER_INTERFACE_ATTRIBUTE char* kpp_tsan_strdup(const char* text)
{
  HeapScope scope(GET_CALLER_PC());
  return text ? duplicate(scope, text, strlen(text)) : nullptr;
}

SANITIZER_INTERFACE_ATTRIBUTE wchar_t* kpp_tsan__wcsdup(const wchar_t* text)
{
  HeapScope scope(GET_CALLER_PC());
  return text ? duplicate(scope, text, wcslen(text)) : nullptr;
}
}
