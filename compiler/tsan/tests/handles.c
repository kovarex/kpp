// What the wrappers tell of handles, locks and errors that kpp's standard library does not use: several waiters for one
// thread, one of them with a handle of its own, a closed handle, a shared lock's condition variable. With an argument:
// `race`, a wait that timed out, which orders nothing, `long`, threads that start and end for half a second, or `unseen`,
// a wait for a thread the runtime never met, which has the id of an ended one it did.
#include <windows.h>
#include <stdio.h>

HANDLE kpp_tsan_CreateThread(SECURITY_ATTRIBUTES*, SIZE_T, LPTHREAD_START_ROUTINE, void*, DWORD, DWORD*);
DWORD kpp_tsan_WaitForSingleObject(HANDLE, DWORD);
void kpp_tsan_AcquireSRWLockExclusive(SRWLOCK*);
void kpp_tsan_ReleaseSRWLockExclusive(SRWLOCK*);
void kpp_tsan_AcquireSRWLockShared(SRWLOCK*);
void kpp_tsan_ReleaseSRWLockShared(SRWLOCK*);
BOOL kpp_tsan_SleepConditionVariableSRW(CONDITION_VARIABLE*, SRWLOCK*, DWORD, ULONG);

static int value;
static int seen[2];
static int ready;
static SRWLOCK lock = SRWLOCK_INIT;
static CONDITION_VARIABLE condition = CONDITION_VARIABLE_INIT;

static DWORD WINAPI write(void* event)
{
  value = 42;
  if (event)
    SetEvent(event);
  return 5;
}

static DWORD WINAPI increment(void* number)
{
  ++*(int*)number;
  return 0;
}

static DWORD WINAPI writeSlowly(void* event)
{
  write(event);
  Sleep(INFINITE);
  return 0;
}

static DWORD WINAPI awaitWriter(void* writer)
{
  kpp_tsan_WaitForSingleObject(writer, INFINITE);
  return value;
}

static DWORD WINAPI makeReady(void* unused)
{
  (void)unused;
  kpp_tsan_AcquireSRWLockExclusive(&lock);
  ready = 7;
  kpp_tsan_ReleaseSRWLockExclusive(&lock);
  WakeAllConditionVariable(&condition);
  return 0;
}

enum { COUNT = 40 };

// Which of the ended threads one that has slept has the id of: Windows gives an id again after all other free ones, some
// 300,000 threads later. (not instrumented: so many accesses push the ended threads' out of the runtime's history)
__attribute__((no_sanitize("thread"))) static int findReused(const DWORD* ids, HANDLE* unseen)
{
  for (int tries = 0; tries < 3000000; ++tries)
  {
    DWORD id;
    *unseen = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)(void*)Sleep, NULL, 0, &id);
    for (int i = 0; i < COUNT; ++i)
      if (ids[i] == id)
        return i;
    CloseHandle(*unseen);
  }
  return -1;
}

static int waitForUnseen(void)
{
  static int values[COUNT];
  DWORD ids[COUNT];
  HANDLE unseen;
  for (int i = 0; i < COUNT; ++i)
  {
    HANDLE thread = kpp_tsan_CreateThread(NULL, 0, increment, &values[i], 0, &ids[i]);
    WaitForSingleObject(thread, INFINITE); // (not told to the runtime)
    CloseHandle(thread);
  }
  Sleep(20); // (an id is told from its last use by the system's clock)
  const int reused = findReused(ids, &unseen);
  if (reused < 0)
    return 0;
  kpp_tsan_WaitForSingleObject(unseen, INFINITE);
  return ++values[reused];
}

static DWORD join(HANDLE thread)
{
  DWORD code = 0;
  kpp_tsan_WaitForSingleObject(thread, INFINITE);
  GetExitCodeThread(thread, &code);
  CloseHandle(thread);
  return code;
}

int main(int count, char** arguments)
{
  const char mode = count > 1 ? arguments[1][0] : 0;
  if (mode == 'r')
  {
    HANDLE event = CreateEventA(NULL, TRUE, FALSE, NULL);
    HANDLE thread = kpp_tsan_CreateThread(NULL, 0, writeSlowly, event, 0, NULL);
    WaitForSingleObject(event, INFINITE); // (not told to the runtime)
    SetLastError(77);
    const DWORD result = kpp_tsan_WaitForSingleObject(thread, 1);
    printf("%lu %lu\n", result, GetLastError());
    ++value;
    return 0;
  }

  if (mode == 'u')
  {
    printf("%d\n", waitForUnseen());
    return 0;
  }

  DWORD id = 0;
  HANDLE writer = kpp_tsan_CreateThread(NULL, 0, write, NULL, CREATE_SUSPENDED, &id);
  HANDLE same;
  DuplicateHandle(GetCurrentProcess(), writer, GetCurrentProcess(), &same, 0, FALSE, DUPLICATE_SAME_ACCESS);
  HANDLE first = kpp_tsan_CreateThread(NULL, 0, awaitWriter, writer, 0, NULL);
  HANDLE second = kpp_tsan_CreateThread(NULL, 0, awaitWriter, same, 0, NULL);
  printf("%d %d\n", id == GetThreadId(writer), WaitForSingleObject(writer, 10) == WAIT_TIMEOUT);
  ResumeThread(writer);
  seen[0] = join(first);
  seen[1] = join(second);
  printf("%d %d %lu\n", seen[0], seen[1], join(writer));
  CloseHandle(same);

  // The system gives ended threads' handles and ids to the next ones.
  const ULONGLONG end = GetTickCount64() + (mode == 'l' ? 500 : 0);
  for (int i = 0; i < 200 || GetTickCount64() < end; ++i)
  {
    value = 0;
    join(kpp_tsan_CreateThread(NULL, 0, write, NULL, 0, NULL));
    ++value;
  }
  printf("%d\n", value);

  kpp_tsan_AcquireSRWLockShared(&lock);
  HANDLE waker = kpp_tsan_CreateThread(NULL, 0, makeReady, NULL, 0, NULL);
  while (!ready)
    kpp_tsan_SleepConditionVariableSRW(&condition, &lock, INFINITE, CONDITION_VARIABLE_LOCKMODE_SHARED);
  printf("%d\n", ready);
  kpp_tsan_ReleaseSRWLockShared(&lock);
  join(waker);

  const BOOL woken = (kpp_tsan_AcquireSRWLockExclusive(&lock), kpp_tsan_SleepConditionVariableSRW(&condition, &lock, 1, 0));
  printf("%d %d\n", woken, GetLastError() == ERROR_TIMEOUT);
  kpp_tsan_ReleaseSRWLockExclusive(&lock);
  SetLastError(0);
  HANDLE none = kpp_tsan_CreateThread(NULL, (SIZE_T)1 << 47, write, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
  printf("%d %d\n", none == NULL, GetLastError() != 0);
  return 0;
}
