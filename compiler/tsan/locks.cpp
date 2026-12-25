// The locks of a Windows program for ThreadSanitizer's runtime: slim reader/writer locks and the condition variables that
// wait with them. Waking a condition variable orders nothing, as in pthreads: its lock does.
#include "threads.h"

// (after the runtime's headers, whose MoveMemory it would rename)
#define WIN32_LEAN_AND_MEAN
#define NOGDI
#include <windows.h>

using namespace __tsan;

extern "C" const IMAGE_DOS_HEADER __ImageBase;

static uptr addressOf(const void* pointer) { return reinterpret_cast<uptr>(pointer); }

static bool isStatic(const void* pointer)
{
  const uptr image = addressOf(&__ImageBase);
  const uptr size = reinterpret_cast<const IMAGE_NT_HEADERS*>(image + __ImageBase.e_lfanew)->OptionalHeader.SizeOfImage;
  return addressOf(pointer) - image < size;
}

extern "C"
{
// kpp's own, called by the destructor its locks have under the detector alone, for the next lock at the address. A static
// lock's is only the program's end, when a thread that still runs may use it: Windows' locks have no end.
SANITIZER_INTERFACE_ATTRIBUTE void __kpp_tsan_lock_ended(SRWLOCK* lock)
{
  if (isStatic(lock))
    return;
  WrapperScope scope(GET_CALLER_PC());
  MutexDestroy(scope.thr, StackTrace::GetCurrentPc(), addressOf(lock));
}

SANITIZER_INTERFACE_ATTRIBUTE void kpp_tsan_AcquireSRWLockExclusive(SRWLOCK* lock)
{
  if (holdsLoadersLock())
    return AcquireSRWLockExclusive(lock);
  WrapperScope scope(GET_CALLER_PC());
  const uptr pc = StackTrace::GetCurrentPc();
  MutexPreLock(scope.thr, pc, addressOf(lock));
  AcquireSRWLockExclusive(lock);
  MutexPostLock(scope.thr, pc, addressOf(lock));
}

SANITIZER_INTERFACE_ATTRIBUTE void kpp_tsan_AcquireSRWLockShared(SRWLOCK* lock)
{
  if (holdsLoadersLock())
    return AcquireSRWLockShared(lock);
  WrapperScope scope(GET_CALLER_PC());
  const uptr pc = StackTrace::GetCurrentPc();
  MutexPreReadLock(scope.thr, pc, addressOf(lock));
  AcquireSRWLockShared(lock);
  MutexPostReadLock(scope.thr, pc, addressOf(lock));
}

SANITIZER_INTERFACE_ATTRIBUTE BOOLEAN kpp_tsan_TryAcquireSRWLockExclusive(SRWLOCK* lock)
{
  if (holdsLoadersLock())
    return TryAcquireSRWLockExclusive(lock);
  WrapperScope scope(GET_CALLER_PC());
  const BOOLEAN locked = TryAcquireSRWLockExclusive(lock);
  if (locked)
    MutexPostLock(scope.thr, StackTrace::GetCurrentPc(), addressOf(lock), MutexFlagTryLock);
  return locked;
}

SANITIZER_INTERFACE_ATTRIBUTE BOOLEAN kpp_tsan_TryAcquireSRWLockShared(SRWLOCK* lock)
{
  if (holdsLoadersLock())
    return TryAcquireSRWLockShared(lock);
  WrapperScope scope(GET_CALLER_PC());
  const BOOLEAN locked = TryAcquireSRWLockShared(lock);
  if (locked)
    MutexPostReadLock(scope.thr, StackTrace::GetCurrentPc(), addressOf(lock), MutexFlagTryLock);
  return locked;
}

SANITIZER_INTERFACE_ATTRIBUTE void kpp_tsan_ReleaseSRWLockExclusive(SRWLOCK* lock)
{
  if (holdsLoadersLock())
    return ReleaseSRWLockExclusive(lock);
  WrapperScope scope(GET_CALLER_PC());
  MutexUnlock(scope.thr, StackTrace::GetCurrentPc(), addressOf(lock));
  ReleaseSRWLockExclusive(lock);
}

SANITIZER_INTERFACE_ATTRIBUTE void kpp_tsan_ReleaseSRWLockShared(SRWLOCK* lock)
{
  if (holdsLoadersLock())
    return ReleaseSRWLockShared(lock);
  WrapperScope scope(GET_CALLER_PC());
  MutexReadUnlock(scope.thr, StackTrace::GetCurrentPc(), addressOf(lock));
  ReleaseSRWLockShared(lock);
}

// The lock is held again after it, however it ended.
SANITIZER_INTERFACE_ATTRIBUTE BOOL kpp_tsan_SleepConditionVariableSRW(CONDITION_VARIABLE* condition, SRWLOCK* lock, DWORD milliseconds, ULONG flags)
{
  if (holdsLoadersLock())
    return SleepConditionVariableSRW(condition, lock, milliseconds, flags);
  WrapperScope scope(GET_CALLER_PC());
  const uptr pc = StackTrace::GetCurrentPc();
  const bool shared = flags & CONDITION_VARIABLE_LOCKMODE_SHARED;
  if (shared)
    MutexReadUnlock(scope.thr, pc, addressOf(lock));
  else
    MutexUnlock(scope.thr, pc, addressOf(lock));
  const BOOL woken = SleepConditionVariableSRW(condition, lock, milliseconds, flags);
  const DWORD error = GetLastError();
  if (shared)
    MutexPostReadLock(scope.thr, pc, addressOf(lock), MutexFlagDoPreLockOnPostLock);
  else
    MutexPostLock(scope.thr, pc, addressOf(lock), MutexFlagDoPreLockOnPostLock);
  SetLastError(error);
  return woken;
}
}
