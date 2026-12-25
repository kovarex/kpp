// What else orders a Windows program's threads, for ThreadSanitizer's runtime: events, semaphores and mutexes, the waits for
// them, critical sections, one-time initialization, and work handed to the system's threads.
//
// A signal releases into a clock and a successful wait acquires it. A manual-reset event stays signalled for any number of
// waits, and nothing here knows which signal ended a wait, so a clock keeps all of them: an order that is not there can
// hide a race, never make up one.
#include "threads.h"

// (after the runtime's headers, whose MoveMemory it would rename)
#define WIN32_LEAN_AND_MEAN
#define NOGDI
#include <windows.h>

namespace __tsan
{
// A handle has no address to keep a clock at: it gets one here. Two that share a place are only ordered more.
alignas(8) static char handlePlaces[1 << 14][8];

static uptr placeOf(HANDLE handle) { return reinterpret_cast<uptr>(handlePlaces[reinterpret_cast<uptr>(handle) / 4 % ARRAY_SIZE(handlePlaces)]); }

static uptr addressOf(const void* pointer) { return reinterpret_cast<uptr>(pointer); }

// The program sees the last error of the system's function, not the runtime's.
template<typename Work>
static ALWAYS_INLINE void keepingError(Work work)
{
  const DWORD error = GetLastError();
  work();
  SetLastError(error);
}

static void acquireHandle(ThreadState* thr, HANDLE handle)
{
  Acquire(thr, StackTrace::GetCurrentPc(), placeOf(handle));
  acquireThreadEnd(thr, handle);
}

static DWORD waited(ThreadState* thr, DWORD result, HANDLE handle)
{
  if (result == WAIT_OBJECT_0 || result == WAIT_ABANDONED_0)
    keepingError([&] { acquireHandle(thr, handle); });
  return result;
}

static DWORD waited(ThreadState* thr, DWORD result, DWORD count, const HANDLE* handles, BOOL all)
{
  const DWORD index = result >= WAIT_ABANDONED_0 ? result - WAIT_ABANDONED_0 : result - WAIT_OBJECT_0;
  if (index < count)
    keepingError([&]
    {
      for (DWORD i = all ? 0 : index; i < (all ? count : index + 1); ++i)
        acquireHandle(thr, handles[i]);
    });
  return result;
}

// Work for a thread of the system's pool, which has this as its clock's address.
struct PoolWork
{
  void* function;
  void* context;
};

static PoolWork* giveWork(ThreadState* thr, void* function, void* context)
{
  auto* work = static_cast<PoolWork*>(InternalAlloc(sizeof(PoolWork)));
  *work = {function, context};
  // (Store: the memory may be an earlier work's)
  ReleaseStore(thr, StackTrace::GetCurrentPc(), addressOf(work));
  return work;
}

static PoolWork takeWork(void* pointer)
{
  WrapperScope scope(GET_CALLER_PC());
  Acquire(scope.thr, StackTrace::GetCurrentPc(), addressOf(pointer));
  const PoolWork work = *static_cast<PoolWork*>(pointer);
  InternalFree(pointer);
  return work;
}

static void CALLBACK runCallback(PTP_CALLBACK_INSTANCE instance, void* pointer)
{
  const PoolWork work = takeWork(pointer);
  reinterpret_cast<PTP_SIMPLE_CALLBACK>(work.function)(instance, work.context);
}

static DWORD WINAPI runWorkItem(void* pointer)
{
  const PoolWork work = takeWork(pointer);
  return reinterpret_cast<LPTHREAD_START_ROUTINE>(work.function)(work.context);
}

struct Initialization
{
  PINIT_ONCE_FN function;
  void* parameter;
};

static BOOL CALLBACK runInitialization(INIT_ONCE* once, void* pointer, void** context)
{
  const auto& initialization = *static_cast<Initialization*>(pointer);
  const BOOL done = initialization.function(once, initialization.parameter, context);
  if (done)
    keepingError([&] { Release(currentThread(), StackTrace::GetCurrentPc(), addressOf(once)); });
  return done;
}
}

using namespace __tsan;

extern "C"
{
SANITIZER_INTERFACE_ATTRIBUTE DWORD kpp_tsan_WaitForSingleObject(HANDLE handle, DWORD milliseconds)
{
  if (holdsLoadersLock())
    return WaitForSingleObject(handle, milliseconds);
  WrapperScope scope(GET_CALLER_PC());
  return waited(scope.thr, WaitForSingleObject(handle, milliseconds), handle);
}

SANITIZER_INTERFACE_ATTRIBUTE DWORD kpp_tsan_WaitForSingleObjectEx(HANDLE handle, DWORD milliseconds, BOOL alertable)
{
  if (holdsLoadersLock())
    return WaitForSingleObjectEx(handle, milliseconds, alertable);
  WrapperScope scope(GET_CALLER_PC());
  return waited(scope.thr, WaitForSingleObjectEx(handle, milliseconds, alertable), handle);
}

SANITIZER_INTERFACE_ATTRIBUTE DWORD kpp_tsan_WaitForMultipleObjects(DWORD count, const HANDLE* handles, BOOL all, DWORD milliseconds)
{
  if (holdsLoadersLock())
    return WaitForMultipleObjects(count, handles, all, milliseconds);
  WrapperScope scope(GET_CALLER_PC());
  return waited(scope.thr, WaitForMultipleObjects(count, handles, all, milliseconds), count, handles, all);
}

SANITIZER_INTERFACE_ATTRIBUTE DWORD kpp_tsan_WaitForMultipleObjectsEx(DWORD count, const HANDLE* handles, BOOL all, DWORD milliseconds, BOOL alertable)
{
  if (holdsLoadersLock())
    return WaitForMultipleObjectsEx(count, handles, all, milliseconds, alertable);
  WrapperScope scope(GET_CALLER_PC());
  return waited(scope.thr, WaitForMultipleObjectsEx(count, handles, all, milliseconds, alertable), count, handles, all);
}

SANITIZER_INTERFACE_ATTRIBUTE DWORD kpp_tsan_SignalObjectAndWait(HANDLE signal, HANDLE handle, DWORD milliseconds, BOOL alertable)
{
  if (holdsLoadersLock())
    return SignalObjectAndWait(signal, handle, milliseconds, alertable);
  WrapperScope scope(GET_CALLER_PC());
  Release(scope.thr, StackTrace::GetCurrentPc(), placeOf(signal));
  return waited(scope.thr, SignalObjectAndWait(signal, handle, milliseconds, alertable), handle);
}

SANITIZER_INTERFACE_ATTRIBUTE BOOL kpp_tsan_SetEvent(HANDLE event)
{
  if (holdsLoadersLock())
    return SetEvent(event);
  WrapperScope scope(GET_CALLER_PC());
  Release(scope.thr, StackTrace::GetCurrentPc(), placeOf(event));
  return SetEvent(event);
}

SANITIZER_INTERFACE_ATTRIBUTE BOOL kpp_tsan_PulseEvent(HANDLE event)
{
  if (holdsLoadersLock())
    return PulseEvent(event);
  WrapperScope scope(GET_CALLER_PC());
  Release(scope.thr, StackTrace::GetCurrentPc(), placeOf(event));
  return PulseEvent(event);
}

SANITIZER_INTERFACE_ATTRIBUTE BOOL kpp_tsan_ReleaseSemaphore(HANDLE semaphore, LONG count, LONG* before)
{
  if (holdsLoadersLock())
    return ReleaseSemaphore(semaphore, count, before);
  WrapperScope scope(GET_CALLER_PC());
  Release(scope.thr, StackTrace::GetCurrentPc(), placeOf(semaphore));
  return ReleaseSemaphore(semaphore, count, before);
}

SANITIZER_INTERFACE_ATTRIBUTE BOOL kpp_tsan_ReleaseMutex(HANDLE mutex)
{
  if (holdsLoadersLock())
    return ReleaseMutex(mutex);
  WrapperScope scope(GET_CALLER_PC());
  Release(scope.thr, StackTrace::GetCurrentPc(), placeOf(mutex));
  return ReleaseMutex(mutex);
}

SANITIZER_INTERFACE_ATTRIBUTE BOOL kpp_tsan_PostQueuedCompletionStatus(HANDLE port, DWORD bytes, ULONG_PTR key, OVERLAPPED* overlapped)
{
  if (holdsLoadersLock())
    return PostQueuedCompletionStatus(port, bytes, key, overlapped);
  WrapperScope scope(GET_CALLER_PC());
  Release(scope.thr, StackTrace::GetCurrentPc(), placeOf(port));
  return PostQueuedCompletionStatus(port, bytes, key, overlapped);
}

SANITIZER_INTERFACE_ATTRIBUTE BOOL kpp_tsan_GetQueuedCompletionStatus(HANDLE port, DWORD* bytes, ULONG_PTR* key, OVERLAPPED** overlapped,
                                                                       DWORD milliseconds)
{
  if (holdsLoadersLock())
    return GetQueuedCompletionStatus(port, bytes, key, overlapped, milliseconds);
  WrapperScope scope(GET_CALLER_PC());
  const BOOL taken = GetQueuedCompletionStatus(port, bytes, key, overlapped, milliseconds);
  // (a failed operation's packet is one too)
  if (taken || *overlapped)
    keepingError([&] { Acquire(scope.thr, StackTrace::GetCurrentPc(), placeOf(port)); });
  return taken;
}

SANITIZER_INTERFACE_ATTRIBUTE void kpp_tsan_EnterCriticalSection(CRITICAL_SECTION* section)
{
  if (holdsLoadersLock())
    return EnterCriticalSection(section);
  WrapperScope scope(GET_CALLER_PC());
  const uptr pc = StackTrace::GetCurrentPc();
  MutexPreLock(scope.thr, pc, addressOf(section), MutexFlagWriteReentrant);
  EnterCriticalSection(section);
  MutexPostLock(scope.thr, pc, addressOf(section), MutexFlagWriteReentrant);
}

SANITIZER_INTERFACE_ATTRIBUTE BOOL kpp_tsan_TryEnterCriticalSection(CRITICAL_SECTION* section)
{
  if (holdsLoadersLock())
    return TryEnterCriticalSection(section);
  WrapperScope scope(GET_CALLER_PC());
  const BOOL entered = TryEnterCriticalSection(section);
  if (entered)
    MutexPostLock(scope.thr, StackTrace::GetCurrentPc(), addressOf(section), MutexFlagWriteReentrant | MutexFlagTryLock);
  return entered;
}

SANITIZER_INTERFACE_ATTRIBUTE void kpp_tsan_LeaveCriticalSection(CRITICAL_SECTION* section)
{
  if (holdsLoadersLock())
    return LeaveCriticalSection(section);
  WrapperScope scope(GET_CALLER_PC());
  MutexUnlock(scope.thr, StackTrace::GetCurrentPc(), addressOf(section));
  LeaveCriticalSection(section);
}

SANITIZER_INTERFACE_ATTRIBUTE void kpp_tsan_DeleteCriticalSection(CRITICAL_SECTION* section)
{
  if (holdsLoadersLock())
    return DeleteCriticalSection(section);
  WrapperScope scope(GET_CALLER_PC());
  MutexDestroy(scope.thr, StackTrace::GetCurrentPc(), addressOf(section));
  DeleteCriticalSection(section);
}

// The section is entered again after it, however it ended.
SANITIZER_INTERFACE_ATTRIBUTE BOOL kpp_tsan_SleepConditionVariableCS(CONDITION_VARIABLE* condition, CRITICAL_SECTION* section, DWORD milliseconds)
{
  if (holdsLoadersLock())
    return SleepConditionVariableCS(condition, section, milliseconds);
  WrapperScope scope(GET_CALLER_PC());
  const uptr pc = StackTrace::GetCurrentPc();
  MutexUnlock(scope.thr, pc, addressOf(section));
  const BOOL woken = SleepConditionVariableCS(condition, section, milliseconds);
  keepingError([&] { MutexPostLock(scope.thr, pc, addressOf(section), MutexFlagWriteReentrant | MutexFlagDoPreLockOnPostLock); });
  return woken;
}

SANITIZER_INTERFACE_ATTRIBUTE BOOL kpp_tsan_InitOnceExecuteOnce(INIT_ONCE* once, PINIT_ONCE_FN function, void* parameter, void** context)
{
  if (holdsLoadersLock())
    return InitOnceExecuteOnce(once, function, parameter, context);
  WrapperScope scope(GET_CALLER_PC());
  Initialization initialization = {function, parameter};
  const BOOL done = InitOnceExecuteOnce(once, runInitialization, &initialization, context);
  if (done)
    keepingError([&] { Acquire(scope.thr, StackTrace::GetCurrentPc(), addressOf(once)); });
  return done;
}

SANITIZER_INTERFACE_ATTRIBUTE BOOL kpp_tsan_TrySubmitThreadpoolCallback(PTP_SIMPLE_CALLBACK function, void* context, PTP_CALLBACK_ENVIRON environment)
{
  if (holdsLoadersLock())
    return TrySubmitThreadpoolCallback(function, context, environment);
  WrapperScope scope(GET_CALLER_PC());
  PoolWork* work = giveWork(scope.thr, reinterpret_cast<void*>(function), context);
  const BOOL given = TrySubmitThreadpoolCallback(runCallback, work, environment);
  if (!given)
    keepingError([&] { InternalFree(work); });
  return given;
}

SANITIZER_INTERFACE_ATTRIBUTE BOOL kpp_tsan_QueueUserWorkItem(LPTHREAD_START_ROUTINE function, void* context, ULONG flags)
{
  if (holdsLoadersLock())
    return QueueUserWorkItem(function, context, flags);
  WrapperScope scope(GET_CALLER_PC());
  PoolWork* work = giveWork(scope.thr, reinterpret_cast<void*>(function), context);
  const BOOL given = QueueUserWorkItem(runWorkItem, work, flags);
  if (!given)
    keepingError([&] { InternalFree(work); });
  return given;
}
}
