// The system's functions a Windows program looks up by name while it runs, as SDL does its locks: it gets the runtime's
// wrappers of them, as the code that names them does.
#include "sanitizer_common/sanitizer_internal_defs.h"

// (after the runtime's headers, whose MoveMemory it would rename)
#define WIN32_LEAN_AND_MEAN
#define NOGDI
#include <windows.h>

#include <string.h>

#define LOOKED_UP(WRAPPED) \
  WRAPPED(AcquireSRWLockExclusive) WRAPPED(AcquireSRWLockShared) WRAPPED(ReleaseSRWLockExclusive) WRAPPED(ReleaseSRWLockShared) \
  WRAPPED(SleepConditionVariableSRW) WRAPPED(TryAcquireSRWLockExclusive) WRAPPED(TryAcquireSRWLockShared) WRAPPED(CreateThread) \
  WRAPPED(DeleteCriticalSection) WRAPPED(EnterCriticalSection) WRAPPED(GetQueuedCompletionStatus) WRAPPED(InitOnceExecuteOnce) \
  WRAPPED(LeaveCriticalSection) WRAPPED(PostQueuedCompletionStatus) WRAPPED(PulseEvent) WRAPPED(QueueUserWorkItem) WRAPPED(ReleaseMutex) \
  WRAPPED(ReleaseSemaphore) WRAPPED(ResumeThread) WRAPPED(SetEvent) WRAPPED(SignalObjectAndWait) WRAPPED(SleepConditionVariableCS) \
  WRAPPED(TryEnterCriticalSection) WRAPPED(TrySubmitThreadpoolCallback) WRAPPED(WaitForMultipleObjects) \
  WRAPPED(WaitForMultipleObjectsEx) WRAPPED(WaitForSingleObject) WRAPPED(WaitForSingleObjectEx)

extern "C"
{
#define DECLARED(NAME) void kpp_tsan_##NAME();
LOOKED_UP(DECLARED)

SANITIZER_INTERFACE_ATTRIBUTE FARPROC kpp_tsan_GetProcAddress(HMODULE module, const char* name)
{
  const FARPROC found = GetProcAddress(module, name);
  const DWORD error = GetLastError();
  // (kernelbase.dll is what the names of an API set, api-ms-win-core-synch-..., stand for; a function may be asked for by its number)
  const bool isSystems = module == GetModuleHandleW(L"kernel32.dll") || module == GetModuleHandleW(L"kernelbase.dll");
  SetLastError(error);
  if (!found || !isSystems || IS_INTRESOURCE(name))
    return found;
#define COMPARED(NAME) \
  if (!strcmp(name, #NAME)) \
    return reinterpret_cast<FARPROC>(&kpp_tsan_##NAME);
  LOOKED_UP(COMPARED)
  return found;
}
}
