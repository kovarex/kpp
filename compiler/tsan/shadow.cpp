// The shadow memory of ThreadSanitizer's runtime on Windows. Its two ranges (MappingWindows in tsan_platform.h) are only
// reserved: Windows counts committed memory against the machine's limit, touched or not, so pages are committed as used.
// The system's own record of what is committed (VirtualQuery) is the only one: other parts of the runtime decommit too.
#include "sanitizer_common/sanitizer_atomic.h"
#include "sanitizer_common/sanitizer_common.h"
#include "sanitizer_common/sanitizer_libc.h"
#include "shadow.h"
#include "threads.h"
#include "tsan_platform.h"

// (after the runtime's headers, whose MoveMemory it would rename)
#define WIN32_LEAN_AND_MEAN
#define NOGDI
#include <windows.h>

extern "C" const IMAGE_DOS_HEADER __ImageBase;

namespace __tsan
{
// What one exception commits: 128 KB of the program's memory, 512 KB in the meta shadow.
static constexpr uptr CHUNK = 256 << 10;

static bool reserved = false;
static atomic_uint64_t commitsOnTouch;
static atomic_uint64_t accessesOutside;
static atomic_uintptr_t firstOutside;

static bool isShadow(uptr address)
{
  return (address >= ShadowBeg() && address < ShadowEnd()) || (address >= MetaShadowBeg() && address < MetaShadowEnd());
}

static bool commit(uptr begin, uptr end)
{
  return VirtualAlloc(reinterpret_cast<void*>(begin), end - begin, MEM_COMMIT, PAGE_READWRITE) != nullptr;
}

// The page after the record of a thread's calls, which has no bound but this one.
static bool isEndOfCalls(const ThreadState* thr, uptr address)
{
  const uptr end = thr && thr->is_inited ? reinterpret_cast<uptr>(thr->shadow_stack_end) : 0;
  return end != 0 && address >= end && address < end + GetPageSizeCached();
}

static LONG CALLBACK commitTouched(EXCEPTION_POINTERS* exception)
{
  const EXCEPTION_RECORD& record = *exception->ExceptionRecord;
  // (a jump to an address there faults again however much is committed: the program crashes as without the detector)
  if (record.ExceptionCode != EXCEPTION_ACCESS_VIOLATION || record.ExceptionInformation[0] == EXCEPTION_EXECUTE_FAULT)
    return EXCEPTION_CONTINUE_SEARCH;
  if (ThreadState* thr = cur_thread(); isEndOfCalls(thr, record.ExceptionInformation[1]))
  {
    Printf("FATAL: ThreadSanitizer: the program's calls are nested deeper than %zu, the most the race detector records; the last ones:\n",
           static_cast<uptr>(thr->shadow_stack_end - thr->shadow_stack));
    PrintCurrentStack(thr, 0);
    Die();
  }
  if (!isShadow(record.ExceptionInformation[1]))
    return EXCEPTION_CONTINUE_SEARCH;
  const uptr begin = RoundDownTo(record.ExceptionInformation[1], CHUNK);
  if (!commit(begin, begin + CHUNK))
  {
    Printf("FATAL: ThreadSanitizer: cannot commit %zu KB of shadow memory at 0x%zx (error %d): the race detector needs up to "
           "2.5 bytes for each byte the program uses\n", CHUNK >> 10, begin, static_cast<int>(GetLastError()));
    Die();
  }
  atomic_fetch_add(&commitsOnTouch, 1, memory_order_relaxed);
  return EXCEPTION_CONTINUE_EXECUTION;
}

// Die would exit with 0: the options, which have its exit code, are not read yet.
[[noreturn]] static void stopAtLoad() { internal__exit(66); }

static void reserve(uptr begin, uptr end, const char* name)
{
  if (VirtualAlloc(reinterpret_cast<void*>(begin), end - begin, MEM_RESERVE, PAGE_READWRITE))
    return;
  const int error = static_cast<int>(GetLastError());
  Printf("FATAL: ThreadSanitizer: cannot reserve the %s at 0x%zx-0x%zx (error %d)\n", name, begin, end, error);
  MEMORY_BASIC_INFORMATION region;
  for (uptr at = begin; at < end && VirtualQuery(reinterpret_cast<void*>(at), &region, sizeof(region));
       at = reinterpret_cast<uptr>(region.BaseAddress) + region.RegionSize)
    if (region.State != MEM_FREE)
    {
      Printf("  0x%zx is taken (%zu KB)\n", reinterpret_cast<uptr>(region.AllocationBase), region.RegionSize >> 10);
      break;
    }
  stopAtLoad();
}

// A TLS callback runs before the program's first initializer, whose allocations could land in the ranges.
static void NTAPI reserveShadow(void*, DWORD reason, void*)
{
  if (reason != DLL_PROCESS_ATTACH || reserved)
    return;
  reserve(ShadowBeg(), ShadowEnd(), "shadow memory");
  reserve(MetaShadowBeg(), MetaShadowEnd(), "meta shadow memory");
  if (!AddVectoredExceptionHandler(1, commitTouched))
  {
    Printf("FATAL: ThreadSanitizer: AddVectoredExceptionHandler failed (error %d)\n", static_cast<int>(GetLastError()));
    stopAtLoad();
  }
  attachMainThread();
  reserved = true;
}
__attribute__((section(".CRT$XLB"), used)) static const PIMAGE_TLS_CALLBACK reserveShadowEntry = reserveShadow;

void commitShadowOf(uptr address, uptr size)
{
  if (size == 0 || !IsAppMem(address) || !IsAppMem(address + size - 1))
    return;
  // (a failure is left to the first touch, which says it)
  const uptr shadow = reinterpret_cast<uptr>(MemToShadow(address));
  commit(shadow, shadow + size * kShadowMultiplier);
  const uptr meta = reinterpret_cast<uptr>(MemToMeta(address));
  commit(meta, meta + RoundUpTo(size, kMetaShadowCell) / kMetaShadowCell * kMetaShadowSize);
}

void InitializeShadowMemory()
{
  if (!reserved)
  {
    Printf("FATAL: ThreadSanitizer: the shadow memory is not reserved: the program's TLS callbacks did not run\n");
    Die();
  }
  const uptr image = reinterpret_cast<uptr>(&__ImageBase);
  commitShadowOf(image, reinterpret_cast<const IMAGE_NT_HEADERS*>(image + __ImageBase.e_lfanew)->OptionalHeader.SizeOfImage);
  ULONG_PTR stackBegin;
  ULONG_PTR stackEnd;
  GetCurrentThreadStackLimits(&stackBegin, &stackEnd);
  commitShadowOf(stackBegin, stackEnd - stackBegin);
}

bool nextCommitted(uptr at, uptr end, uptr* from, uptr* to)
{
  MEMORY_BASIC_INFORMATION region;
  for (uptr next; at < end; at = next)
  {
    CHECK(VirtualQuery(reinterpret_cast<void*>(at), &region, sizeof(region)));
    next = reinterpret_cast<uptr>(region.BaseAddress) + region.RegionSize;
    if (region.State != MEM_COMMIT)
      continue;
    *from = at;
    *to = Min(next, end);
    return true;
  }
  return false;
}

template<typename Visit>
static void forEachCommitted(uptr begin, uptr end, Visit visit)
{
  uptr from;
  uptr to;
  for (uptr at = begin; nextCommitted(at, end, &from, &to); at = to)
    visit(from, to);
}

// Decommitting zeroes without touching, which a memset does to every page. Other threads go on meanwhile: one that
// touches a page in between commits it again. Committing at once saves the exceptions of the program's next accesses.
void ZeroShadowRange(uptr begin, uptr end)
{
  if (!VirtualFree(reinterpret_cast<void*>(begin), end - begin, MEM_DECOMMIT))
  {
    Printf("FATAL: ThreadSanitizer: cannot reset the shadow memory at 0x%zx (error %d)\n", begin, static_cast<int>(GetLastError()));
    Die();
  }
  commit(begin, end); // (a failure is left to the first touch, which says it)
}

void ResetShadowMemory()
{
  forEachCommitted(ShadowBeg(), ShadowEnd(), ZeroShadowRange);
}

void CountAccessOutsideLayout(ThreadState* thr, uptr pc, uptr address)
{
  // (it would succeed, and could change what the detector knows)
  if (isShadow(address))
  {
    Printf("FATAL: ThreadSanitizer: the program accessed 0x%zx, which is the race detector's own memory, through a wrong pointer:\n", address);
    PrintCurrentStack(thr, pc);
    Die();
  }
  if (atomic_fetch_add(&accessesOutside, 1, memory_order_relaxed) == 0)
    atomic_store_relaxed(&firstOutside, address);
}

struct ShadowSize
{
  uptr shadow = 0;
  uptr meta = 0;
};

static ShadowSize committedShadow()
{
  ShadowSize size;
  forEachCommitted(ShadowBeg(), ShadowEnd(), [&](uptr from, uptr to) { size.shadow += to - from; });
  forEachCommitted(MetaShadowBeg(), MetaShadowEnd(), [&](uptr from, uptr to) { size.meta += to - from; });
  return size;
}

// TSAN_OPTIONS=profile_memory: a line each time the background thread wakes.
void WriteMemoryProfile(char* buffer, uptr size, u64 uptime)
{
  const ShadowSize shadow = committedShadow();
  uptr threads;
  uptr running;
  ctx->thread_registry.GetNumberOfThreads(&threads, &running);
  internal_snprintf(buffer, size, "%llus: RSS %zu MB: shadow:%zu meta:%zu threads:%zu/%zu\n", uptime / 1000000000,
                    GetRSS() >> 20, shadow.shadow >> 20, shadow.meta >> 20, running, threads);
}

void printShadowSummary()
{
  if (const u64 count = atomic_load_relaxed(&accessesOutside))
    Printf("ThreadSanitizer: WARNING: %llu accesses were not checked: their addresses (the first: 0x%zx) are outside the memory "
           "the race detector covers\n", count, atomic_load_relaxed(&firstOutside));
  if (!Verbosity())
    return;
  const ShadowSize size = committedShadow();
  Printf("ThreadSanitizer: committed %zu KB of shadow and %zu KB of meta shadow, %llu times on touch\n", size.shadow >> 10,
         size.meta >> 10, atomic_load_relaxed(&commitsOnTouch));
}
}
