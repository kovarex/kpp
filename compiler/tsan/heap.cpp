// The heap of a Windows program for ThreadSanitizer's runtime, and the memory it maps itself (VirtualAlloc, MapViewOfFile),
// which is new to the program each time. The heap's blocks are the system's; the runtime is told of each,
// and its record of one lies in the meta shadow of the block's first bytes. A block C code gets or frees stays unknown.
//
// C code can get any block the system has, so one kpp code frees goes back with nothing in its shadow: what kpp code did
// with it would be a race with, or a use after free by, the next that reads what C code put there. The shadow of a freed
// block is what a later use of it is found by, so a thread holds the blocks it freed last back for a while.
#define _CRT_NONSTDC_NO_DEPRECATE // (strdup, which is wrapped by that name too)
#define _CRTIMP // (not dllimport for MinGW-w64: a library may define one of these functions itself)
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

// Gives a block back to the system, all of whose shadow is as if never used.
static void giveBack(void* block, uptr size, bool aligned)
{
  MemoryResetRange(nullptr, 0, reinterpret_cast<uptr>(block), size);
  if (aligned)
    _aligned_free(block);
  else
    free(block);
}

// Where the memory that was reserved with this address as its first ends.
static uptr endOfReservation(uptr begin)
{
  MEMORY_BASIC_INFORMATION region;
  uptr end = begin;
  while (VirtualQuery(reinterpret_cast<void*>(end), &region, sizeof(region)) && region.State != MEM_FREE &&
         reinterpret_cast<uptr>(region.AllocationBase) == begin)
    end = reinterpret_cast<uptr>(region.BaseAddress) + region.RegionSize;
  return end;
}

// Whole pages are as if never used. Only the shadow they have is reset: a reservation can be larger than the machine's memory.
static void forgetPages(ThreadState* thr, uptr begin, uptr end)
{
  if (begin >= end || !thr->is_inited || thr->ignore_interceptors || IsOutsideLayout(begin) || IsOutsideLayout(end - 1))
    return;
  forgetObjects(thr, begin, end - begin);
  const uptr shadow = reinterpret_cast<uptr>(MemToShadow(begin));
  uptr from;
  uptr to;
  for (uptr at = shadow; nextCommitted(at, shadow + (end - begin) * kShadowMultiplier, &from, &to); at = to)
    ZeroShadowRange(from, to);
}

// The blocks a thread freed last, the oldest first.
class HeldBlocks
{
  static constexpr uptr MOST_BLOCKS = 1024;
  static constexpr uptr MOST_BYTES = 1 << 20;

  struct Block
  {
    void* begin;
    u32 size;
    bool aligned;
  };

  Block blocks[MOST_BLOCKS];
  uptr given; // how many blocks were ever given back, and added
  uptr added;
  uptr bytes;

  void giveOldestBack()
  {
    const Block block = this->blocks[this->given++ % MOST_BLOCKS];
    this->bytes -= block.size;
    giveBack(block.begin, block.size, block.aligned);
  }

public:
  // The system unmaps a larger block once it is free (from 508 KB on), so a use of it stops the program anyway.
  static constexpr uptr LARGEST = MOST_BYTES / 2;

  void add(void* begin, uptr size, bool aligned)
  {
    while (this->added != this->given && (this->added - this->given == MOST_BLOCKS || this->bytes + size > MOST_BYTES))
      this->giveOldestBack();
    this->blocks[this->added++ % MOST_BLOCKS] = {begin, static_cast<u32>(size), aligned};
    this->bytes += size;
  }

  void giveAllBack()
  {
    while (this->added != this->given)
      this->giveOldestBack();
  }
};

void releaseHeldBlocks(ProgramThread* thread)
{
  if (!thread->heldBlocks)
    return;
  thread->heldBlocks->giveAllBack();
  InternalFree(thread->heldBlocks);
  thread->heldBlocks = nullptr;
}

// What a wrapper of the heap's functions does for its thread. (inlined: a report's frame is the wrapper's)
class HeapScope : private LastError, public WrapperScope
{
public:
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

  ALWAYS_INLINE void release(void* pointer) { this->release(pointer, _msize(pointer), false); }

  ALWAYS_INLINE void releaseAligned(void* pointer)
  {
    // (the C library asks for the alignment to tell the size: a block of C code's stays unknown)
    const MBlock* record = this->isRecorded(reinterpret_cast<uptr>(pointer), 0) ? ctx->metamap.GetBlock(reinterpret_cast<uptr>(pointer)) : nullptr;
    this->release(pointer, record ? Max<uptr>(record->siz, 1) : 0, true);
  }

  static bool isHeld(uptr block) { return LoadShadow(MemToShadow(block)) == Shadow::FreedMarker(); }

  static ALWAYS_INLINE void reportFreedTwice(ThreadState* thr, uptr block, uptr size)
  {
    SlotLocker locker(thr);
    MemoryRangeFreed(thr, StackTrace::GetCurrentPc(), block, size);
    StoreShadow(MemToShadow(block), Shadow::FreedMarker()); // (the report took it away, and the block is still held)
  }

private:
  bool isRecorded(uptr block, uptr size) const
  {
    return this->thr->is_inited && !this->thr->ignore_interceptors && !IsOutsideLayout(block) && !IsOutsideLayout(block + size);
  }

  // size: the block's to the C library.
  ALWAYS_INLINE void release(void* pointer, uptr size, bool aligned)
  {
    const uptr block = reinterpret_cast<uptr>(pointer);
    if (!this->isRecorded(block, size))
      return aligned ? _aligned_free(pointer) : free(pointer);
    const MBlock* record = ctx->metamap.GetBlock(block);
    // Another size is another block's: C code freed the one recorded, and C code got this one.
    const bool isOurs = record && size == Max<uptr>(record->siz, 1);
    if (!record && isHeld(block))
      return reportFreedTwice(this->thr, block, size);
    if (isOurs)
    {
      SlotLocker locker(this->thr);
      MemoryRangeFreed(this->thr, StackTrace::GetCurrentPc(), block, size);
    }
    // (after it: a report of this free names the block)
    forgetObjects(this->thr, block, size);
    if (!isOurs || size > HeldBlocks::LARGEST)
      giveBack(pointer, size, aligned);
    else
    {
      HeldBlocks*& held = reinterpret_cast<ProgramThread*>(this->thr)->heldBlocks;
      if (!held)
        held = static_cast<HeldBlocks*>(InternalCalloc(1, sizeof(HeldBlocks)));
      held->add(pointer, size, aligned);
    }
    this->error = GetLastError();
  }
};

// Before the program's C and C++ libraries free or move a block, whose blocks stay unknown: what kpp code did with this one says
// nothing about the next at its address. Its races are not looked for, as what orders C code's threads may be unseen. False,
// and a report, for a block kpp code has freed, which its thread still holds back: it is not C code's to give to the system.
// [memory, size): what the block takes of the heap, block with it.
static ALWAYS_INLINE bool leaveToC(uptr block, uptr memory, uptr size, uptr caller)
{
  if (IsOutsideLayout(memory) || IsOutsideLayout(memory + size))
    return true;
  const LastError error;
  // (a report, and forgetting what lies in the block, need the runtime's locks)
  const bool mayLock = !holdsLoadersLock();
  if (HeapScope::isHeld(block))
  {
    if (!mayLock)
      return false;
    WrapperScope scope(caller);
    HeapScope::reportFreedTwice(scope.thr, block, memory + size - block);
    return false;
  }
  // (a thread the runtime has not met stays so)
  if (ThreadState* thr = cur_thread(); thr && thr->is_inited && mayLock)
    forgetObjects(thr, memory, size);
  MemoryResetRange(nullptr, 0, memory, size);
  return true;
}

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

// By the function of the wrapper's name, which a library linked in may define itself.
template<typename Char>
static ALWAYS_INLINE Char* duplicate(HeapScope& scope, const Char* text, uptr length, Char* (*function)(const Char*))
{
  const uptr size = (length + 1) * sizeof(Char);
  auto* copy = static_cast<Char*>(scope.allocated(function(text), size));
  if (copy && scope.thr->is_inited && !scope.thr->ignore_interceptors)
    MemoryAccessRange(scope.thr, StackTrace::GetCurrentPc(), reinterpret_cast<uptr>(text), size, false);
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
  scope.release(block);
}

// What `free`, `realloc` and `_aligned_free` are in the program's C and C++ libraries.
SANITIZER_INTERFACE_ATTRIBUTE void kpp_tsan_freeOfC(void* block)
{
  if (block && leaveToC(reinterpret_cast<uptr>(block), reinterpret_cast<uptr>(block), _msize(block), GET_CALLER_PC()))
    free(block);
}

SANITIZER_INTERFACE_ATTRIBUTE void* kpp_tsan_reallocOfC(void* block, size_t size)
{
  if (!block || leaveToC(reinterpret_cast<uptr>(block), reinterpret_cast<uptr>(block), _msize(block), GET_CALLER_PC()))
    return realloc(block, size);
  // (reported: a program that goes on gets a block of its own)
  void* moved = size ? malloc(size) : nullptr;
  if (moved)
    __builtin_memcpy(moved, block, Min<uptr>(_msize(block), size));
  return moved;
}

SANITIZER_INTERFACE_ATTRIBUTE void kpp_tsan__aligned_freeOfC(void* block)
{
  if (!block)
    return;
  // The C library keeps the address malloc gave it right before the block, and tells no size without the alignment.
  void* const memory = reinterpret_cast<void**>(RoundDownTo(reinterpret_cast<uptr>(block), sizeof(void*)))[-1];
  if (leaveToC(reinterpret_cast<uptr>(block), reinterpret_cast<uptr>(memory), _msize(memory), GET_CALLER_PC()))
    _aligned_free(block);
}

// Always moves: in the C library's own the old block could be another thread's before the runtime knows it is freed.
SANITIZER_INTERFACE_ATTRIBUTE void* kpp_tsan_realloc(void* block, size_t size)
{
  HeapScope scope(GET_CALLER_PC());
  if (!block)
    return scope.allocated(malloc(size), size);
  void* moved = nullptr;
  if (size)
  {
    moved = scope.allocated(malloc(size), size);
    if (!moved)
      return nullptr;
    __builtin_memcpy(moved, block, Min<uptr>(_msize(block), size));
  }
  scope.release(block);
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
  scope.releaseAligned(block);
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
  scope.releaseAligned(block);
  return moved;
}

// Memory is forgotten when it is given back, before another thread can have it, and when it is taken, for what gave it back
// unseen.
SANITIZER_INTERFACE_ATTRIBUTE void* kpp_tsan_VirtualAlloc(void* address, SIZE_T size, DWORD type, DWORD protection)
{
  WrapperScope scope(GET_CALLER_PC());
  void* memory = VirtualAlloc(address, size, type, protection);
  const LastError error;
  // (pages committed in a reservation may be in use already)
  if (memory && (!address || (type & MEM_RESERVE)))
    forgetPages(scope.thr, reinterpret_cast<uptr>(memory), endOfReservation(reinterpret_cast<uptr>(memory)));
  return memory;
}

SANITIZER_INTERFACE_ATTRIBUTE BOOL kpp_tsan_VirtualFree(void* address, SIZE_T size, DWORD type)
{
  WrapperScope scope(GET_CALLER_PC());
  {
    const LastError error;
    const uptr begin = RoundDownTo(reinterpret_cast<uptr>(address), GetPageSizeCached());
    // (without a size it is all of the reservation, or fails where the address is not its first)
    const uptr end = size ? RoundUpTo(reinterpret_cast<uptr>(address) + size, GetPageSizeCached()) : endOfReservation(begin);
    forgetPages(scope.thr, begin, end);
  }
  return VirtualFree(address, size, type);
}

SANITIZER_INTERFACE_ATTRIBUTE void* kpp_tsan_MapViewOfFile(HANDLE mapping, DWORD access, DWORD offsetHigh, DWORD offsetLow, SIZE_T size)
{
  WrapperScope scope(GET_CALLER_PC());
  void* view = MapViewOfFile(mapping, access, offsetHigh, offsetLow, size);
  const LastError error;
  if (view)
    forgetPages(scope.thr, reinterpret_cast<uptr>(view), endOfReservation(reinterpret_cast<uptr>(view)));
  return view;
}

SANITIZER_INTERFACE_ATTRIBUTE BOOL kpp_tsan_UnmapViewOfFile(const void* view)
{
  WrapperScope scope(GET_CALLER_PC());
  {
    const LastError error;
    MEMORY_BASIC_INFORMATION region;
    // (any address of a view will do)
    if (VirtualQuery(view, &region, sizeof(region)) && region.State != MEM_FREE && region.Type != MEM_PRIVATE)
    {
      const uptr begin = reinterpret_cast<uptr>(region.AllocationBase);
      forgetPages(scope.thr, begin, endOfReservation(begin));
    }
  }
  return UnmapViewOfFile(view);
}

SANITIZER_INTERFACE_ATTRIBUTE char* kpp_tsan__strdup(const char* text)
{
  HeapScope scope(GET_CALLER_PC());
  return text ? duplicate(scope, text, strlen(text), _strdup) : nullptr;
}

SANITIZER_INTERFACE_ATTRIBUTE char* kpp_tsan_strdup(const char* text)
{
  HeapScope scope(GET_CALLER_PC());
  return text ? duplicate(scope, text, strlen(text), strdup) : nullptr;
}

SANITIZER_INTERFACE_ATTRIBUTE wchar_t* kpp_tsan__wcsdup(const wchar_t* text)
{
  HeapScope scope(GET_CALLER_PC());
  return text ? duplicate(scope, text, wcslen(text), _wcsdup) : nullptr;
}
}
