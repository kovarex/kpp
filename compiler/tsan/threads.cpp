// The threads of a Windows program for ThreadSanitizer's runtime. A thread kpp code starts begins in
// __tsan_thread_start_func; one it did not start (a thread pool's, a driver's) is met at the first kpp function it
// enters, since most never enter one.
//
// A thread's end is only noted while the system ends it: the loader's lock is held then, and a thread writing a report
// holds the runtime's locks while it loads dbghelp.dll, which takes the loader's. What an end needs is done by the next
// thread that starts, waits or exits.
#include "sanitizer_common/sanitizer_atomic.h"
#include "sanitizer_common/sanitizer_common.h"
#include "sanitizer_common/sanitizer_dense_map.h"
#include "sanitizer_common/sanitizer_libc.h"
#include "sanitizer_common/sanitizer_mutex.h"
#include "sanitizer_common/sanitizer_placement_new.h"
#include "shadow.h"
#include "threads.h"

// (after the runtime's headers, whose MoveMemory it would rename)
#define WIN32_LEAN_AND_MEAN
#define NOGDI
#include <windows.h>

#include <errno.h>
#include <process.h>

extern "C" const IMAGE_DOS_HEADER __ImageBase;
extern "C" ULONG _tls_index;

namespace __tsan
{
// What a waiter for a thread's end acquires. The clock is void after a reset of the shadow, which starts another epoch.
struct ThreadEnd
{
  VectorClock* clock;
  uptr epoch;
  u64 created; // when the thread was: an id becomes another's, which a DLL may have started unseen
};

using ThreadEnds = DenseMap<u32, ThreadEnd>;

alignas(ProgramThread) static char mainThread[sizeof(ProgramThread)];
static atomic_uintptr_t endedThreads; // a list through nextEnded
static Mutex endsMutex;               // of threadEnds, and held while ended threads are processed
// By the system's thread id, which stays the thread's as long as a handle to it is open: whichever handle a waiter has.
alignas(ThreadEnds) static char threadEndsPlace[sizeof(ThreadEnds)];
static ThreadEnds* threadEnds;

// What a thread created suspended starts after: ResumeThread releases into the place of the thread's id, not knowing whether
// the thread runs already. Two that share a place are only ordered more.
alignas(8) static char startPlaces[1 << 12][8];

static uptr startPlaceOf(DWORD id) { return reinterpret_cast<uptr>(startPlaces[id / 4 % ARRAY_SIZE(startPlaces)]); }

// (a handle of the thread's stays right after its end; 0 when it does not say)
static u64 creationTime(HANDLE thread)
{
  FILETIME created, ended, kernel, user;
  if (!GetThreadTimes(thread, &created, &ended, &kernel, &user))
    return 0;
  return static_cast<u64>(created.dwHighDateTime) << 32 | created.dwLowDateTime;
}

void attachMainThread()
{
  set_cur_thread(reinterpret_cast<ThreadState*>(mainThread));
  reinterpret_cast<ProgramThread*>(mainThread)->created = creationTime(GetCurrentThread());
  attachThreadLocals();
}

bool holdsLoadersLock()
{
  const uptr process = __readgsqword(0x60); // TEB.ProcessEnvironmentBlock
  const auto* lock = *reinterpret_cast<const RTL_CRITICAL_SECTION* const*>(process + 0x110); // PEB.LoaderLock
  return reinterpret_cast<uptr>(lock->OwningThread) == GetCurrentThreadId();
}

ScopedLastError::ScopedLastError() : error_(GetLastError()) {}
ScopedLastError::~ScopedLastError() { SetLastError(error_); }

static ThreadEnds& ends()
{
  if (!threadEnds)
    threadEnds = new (threadEndsPlace) ThreadEnds();
  return *threadEnds;
}

static void processEnd(ProgramThread* thread)
{
  ThreadState* thr = &thread->state;
  ThreadState* self = cur_thread();
  set_cur_thread(thr);
  ThreadEnd& end = ends()[thr->tctx->os_id];
  {
    SlotLocker locker(thr);
    thr->clock.ReleaseStore(&end.clock);
    end.epoch = ctx->global_epoch;
    end.created = thread->created;
    IncrementEpoch(thr);
  }
  // Both are other memory by now, whose shadow is not this thread's to reset: its end was noted with that done.
  thr->stk_addr = 0;
  thr->stk_size = 0;
  thr->tls_addr = 0;
  thr->tls_size = 0;
  releaseHeldBlocks(thread);
  Processor* processor = thr->proc();
  ThreadFinish(thr);
  ProcUnwire(processor, thr);
  ProcDestroy(processor);
  set_cur_thread(self);
  if (thread != reinterpret_cast<ProgramThread*>(mainThread))
    InternalFree(thread);
}

static void processEndedThreadsLocked() SANITIZER_REQUIRES(endsMutex)
{
  auto* thread = reinterpret_cast<ProgramThread*>(atomic_exchange(&endedThreads, 0, memory_order_acquire));
  while (thread)
  {
    ProgramThread* next = thread->nextEnded;
    processEnd(thread);
    thread = next;
  }
}

void processEndedThreads()
{
  Lock lock(&endsMutex);
  processEndedThreadsLocked();
}

static void NTAPI noteThreadEnd(void*, DWORD reason, void*)
{
  ThreadState* thr = cur_thread();
  if (reason != DLL_THREAD_DETACH || !thr || !thr->is_inited)
    return;
  set_cur_thread(nullptr);
  auto* thread = reinterpret_cast<ProgramThread*>(thr);
  // C code may get their heap blocks next, whose memory is new to kpp code then.
  MemoryResetRange(thr, 0, thr->tls_addr, thr->tls_size);
  MemoryResetRange(thr, 0, thread->errorNumber, sizeof(int));
  // The rest of the end runs on the stack, but no kpp code. (it takes none of the runtime's locks)
  DontNeedShadowFor(thr->stk_addr, thr->stk_size);
  uptr head = atomic_load_relaxed(&endedThreads);
  do
    thread->nextEnded = reinterpret_cast<ProgramThread*>(head);
  while (!atomic_compare_exchange_weak(&endedThreads, &head, reinterpret_cast<uptr>(thread), memory_order_release));
}
__attribute__((section(".CRT$XLY"), used)) static const PIMAGE_TLS_CALLBACK noteThreadEndEntry = noteThreadEnd;

// The program's thread_local variables lie in a heap block, often the one of a thread that ended: like the stack, they
// are the new thread's from here on.
static void takeThreadLocals(ThreadState* thr, uptr pc)
{
  const uptr image = reinterpret_cast<uptr>(&__ImageBase);
  const IMAGE_DATA_DIRECTORY& entry = reinterpret_cast<const IMAGE_NT_HEADERS*>(image + __ImageBase.e_lfanew)
                                        ->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS];
  const auto* directory = reinterpret_cast<const IMAGE_TLS_DIRECTORY*>(image + entry.VirtualAddress);
  const uptr size = directory->EndAddressOfRawData - directory->StartAddressOfRawData + directory->SizeOfZeroFill;
  const uptr begin = reinterpret_cast<uptr*>(__readgsqword(0x58))[_tls_index]; // TEB.ThreadLocalStoragePointer
  thr->tls_addr = begin;
  thr->tls_size = size;
  const uptr aligned = RoundDownTo(begin, kShadowCell);
  MemoryRangeImitateWrite(thr, pc, aligned, RoundUpTo(begin + size, kShadowCell) - aligned);
  // (its errno too is in a block an earlier thread's use may show in. Not a write of this thread's: the C library frees the
  // block before the end of the thread is noted, and it can be C code's by then)
  const uptr errorNumber = reinterpret_cast<uptr>(&errno);
  reinterpret_cast<ProgramThread*>(thr)->errorNumber = errorNumber;
  MemoryResetRange(thr, pc, RoundDownTo(errorNumber, kShadowCell), kShadowCell);
}

// The state the runtime's own allocations need already.
static ThreadState* prepareThread()
{
  processEndedThreads();
  MaybeSpawnBackgroundThread();
  auto* thread = static_cast<ProgramThread*>(InternalAlloc(sizeof(ProgramThread), nullptr, alignof(ProgramThread)));
  internal_memset(thread, 0, sizeof(ProgramThread));
  ThreadState* thr = &thread->state;
  set_cur_thread(thr);
  ProcWire(ProcCreate(), thr);
  return thr;
}

static void enterThread(ThreadState* thr, Tid tid, ThreadType type)
{
  ULONG_PTR stackBegin;
  ULONG_PTR stackEnd;
  GetCurrentThreadStackLimits(&stackBegin, &stackEnd);
  commitShadowOf(stackBegin, stackEnd - stackBegin);
  reinterpret_cast<ProgramThread*>(thr)->created = creationTime(GetCurrentThread());
  ThreadStart(thr, tid, GetCurrentThreadId(), type);
  takeThreadLocals(thr, StackTrace::GetCurrentPc());
}

// It has no known creator, so nothing orders it after another thread's writes.
ThreadState* EnterForeignThread()
{
  const DWORD error = GetLastError();
  if (!ctx || !ctx->initialized)
  {
    Printf("FATAL: ThreadSanitizer: a thread runs the program's code before the program's initialization\n");
    internal__exit(66);
  }
  ThreadState* thr = prepareThread();
  enterThread(thr, ThreadCreate(nullptr, 0, 0, true), ThreadType::Worker);
  SetLastError(error);
  return thr;
}

struct StartArguments
{
  LPTHREAD_START_ROUTINE start;
  void* parameter;
  Tid tid;
  bool suspended; // until the program resumes it
};

// By this name a report leaves it out of the thread's stack, where a tail call would have put its caller.
extern "C" __attribute__((disable_tail_calls)) DWORD WINAPI __tsan_thread_start_func(void* pointer)
{
  const StartArguments arguments = *static_cast<StartArguments*>(pointer);
  InternalFree(pointer);
  ThreadState* thr = prepareThread();
  enterThread(thr, arguments.tid, ThreadType::Regular);
  if (arguments.suspended)
    Acquire(thr, StackTrace::GetCurrentPc(), startPlaceOf(GetCurrentThreadId()));
  return arguments.start(arguments.parameter);
}

// 0 for what is no thread. A handle that may only wait or resume does not tell its thread: a duplicate that may is asked.
static DWORD threadIdOf(HANDLE handle, u64* created = nullptr)
{
  DWORD id = GetThreadId(handle);
  if (id != 0 && created)
    *created = creationTime(handle);
  HANDLE asking;
  if (id == 0 && GetLastError() == ERROR_ACCESS_DENIED &&
      DuplicateHandle(GetCurrentProcess(), handle, GetCurrentProcess(), &asking, THREAD_QUERY_LIMITED_INFORMATION, FALSE, 0))
  {
    id = GetThreadId(asking);
    if (created)
      *created = creationTime(asking);
    CloseHandle(asking);
  }
  return id;
}

void acquireThreadEnd(ThreadState* thr, void* handle)
{
  u64 created = 0;
  const DWORD id = threadIdOf(handle, &created);
  if (id == 0)
    return;
  Lock lock(&endsMutex);
  processEndedThreadsLocked();
  const auto* end = ends().find(id);
  if (!end || end->second.created != created)
    return;
  SlotLocker locker(thr);
  if (end->second.epoch == ctx->global_epoch)
    thr->clock.Acquire(end->second.clock);
}

// The runtime knows the thread before it runs: it starts suspended.
template<typename Create>
static ALWAYS_INLINE HANDLE createThread(ThreadState* thr, LPTHREAD_START_ROUTINE start, void* parameter, DWORD flags, DWORD* id, Create create)
{
  auto* arguments = static_cast<StartArguments*>(InternalAlloc(sizeof(StartArguments)));
  *arguments = {start, parameter, kInvalidTid, (flags & CREATE_SUSPENDED) != 0};
  DWORD threadId = 0;
  HANDLE thread = create(arguments, &threadId);
  const DWORD error = GetLastError();
  if (!thread)
  {
    InternalFree(arguments);
    SetLastError(error);
    return nullptr;
  }
  {
    // (the id may be an ended thread's)
    Lock lock(&endsMutex);
    processEndedThreadsLocked();
    if (auto* end = ends().find(threadId))
    {
      DestroyAndFree(end->second.clock);
      ends().erase(threadId);
    }
  }
  // Detached to the runtime: its join is for one waiter, a handle has any number.
  arguments->tid = ThreadCreate(thr, StackTrace::GetCurrentPc(), 0, true);
  if (id)
    *id = threadId;
  if (!(flags & CREATE_SUSPENDED))
    ResumeThread(thread);
  SetLastError(error);
  return thread;
}
}

using namespace __tsan;

extern "C"
{
SANITIZER_INTERFACE_ATTRIBUTE HANDLE kpp_tsan_CreateThread(SECURITY_ATTRIBUTES* attributes, SIZE_T stackSize, LPTHREAD_START_ROUTINE start,
                                                           void* parameter, DWORD flags, DWORD* id)
{
  if (holdsLoadersLock())
    return CreateThread(attributes, stackSize, start, parameter, flags, id);
  WrapperScope scope(GET_CALLER_PC());
  return createThread(scope.thr, start, parameter, flags, id, [&](StartArguments* arguments, DWORD* threadId)
  {
    return CreateThread(attributes, stackSize, __tsan_thread_start_func, arguments, flags | CREATE_SUSPENDED, threadId);
  });
}

SANITIZER_INTERFACE_ATTRIBUTE uintptr_t kpp_tsan__beginthreadex(void* attributes, unsigned stackSize, _beginthreadex_proc_type start,
                                                                void* parameter, unsigned flags, unsigned* id)
{
  if (holdsLoadersLock())
    return _beginthreadex(attributes, stackSize, start, parameter, flags, id);
  WrapperScope scope(GET_CALLER_PC());
  HANDLE thread = createThread(scope.thr, reinterpret_cast<LPTHREAD_START_ROUTINE>(start), parameter, flags, reinterpret_cast<DWORD*>(id),
                               [&](StartArguments* arguments, DWORD* created)
  {
    return reinterpret_cast<HANDLE>(_beginthreadex(attributes, stackSize, reinterpret_cast<_beginthreadex_proc_type>(__tsan_thread_start_func),
                                                   arguments, flags | CREATE_SUSPENDED, reinterpret_cast<unsigned*>(created)));
  });
  return reinterpret_cast<uintptr_t>(thread);
}

SANITIZER_INTERFACE_ATTRIBUTE DWORD kpp_tsan_ResumeThread(HANDLE thread)
{
  if (holdsLoadersLock())
    return ResumeThread(thread);
  WrapperScope scope(GET_CALLER_PC());
  const DWORD error = GetLastError();
  if (const DWORD id = threadIdOf(thread))
    Release(scope.thr, StackTrace::GetCurrentPc(), startPlaceOf(id));
  SetLastError(error);
  return ResumeThread(thread);
}
}
