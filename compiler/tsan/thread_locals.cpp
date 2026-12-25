// The thread_local variables of a Windows program for ThreadSanitizer's runtime: their destructors, of kpp code and of the
// C++ libraries linked in, are registered here. The C++ runtimes run an ending thread's in a TLS callback, under the
// loader's lock: one that waits there for a lock of this runtime's stops the program when that lock's holder is loading
// dbghelp.dll for a report. A fiber-local slot's callback runs before, without the loader's lock.
//
// Visual C++ code registers its own in a TLS callback, before the thread's start: nothing here may use this runtime's
// locks, allocator or thread states.
#include "sanitizer_common/sanitizer_internal_defs.h"
#include "threads.h"

// (after the runtime's headers, whose MoveMemory it would rename)
#define WIN32_LEAN_AND_MEAN
#define NOGDI
#include <windows.h>

#ifdef _MSC_VER
extern "C" int __tlregdtor(void (*function)());
#else
extern "C" int __cxa_thread_atexit(void (*destroy)(void*), void* object, void* module);
#endif

namespace __tsan
{
struct ThreadLocal
{
  ThreadLocal* next;
  void (*destroy)(void*);
  void* object;
};

// Lists, the last built first.
static THREADLOCAL ThreadLocal* threadLocals;
// Destroyed after the statics when the thread ends the program: kpp code's for windows-gnu (docs/design.md, "thread_local").
static THREADLOCAL ThreadLocal* lateThreadLocals;

static DWORD slot;
static BOOLEAN(NTAPI* isShuttingDown)();

static bool add(ThreadLocal*& list, void (*destroy)(void*), void* object)
{
  auto* added = static_cast<ThreadLocal*>(HeapAlloc(GetProcessHeap(), 0, sizeof(ThreadLocal)));
  if (!added || !FlsSetValue(slot, added)) // (any value but null has the callback called)
    return false;
  *added = {list, destroy, object};
  list = added;
  return true;
}

static void destroyAll(ThreadLocal*& list)
{
  // ExitProcess, called by itself, has ended the other threads, whichever locks of this runtime's they held.
  if (isShuttingDown())
    return;
  while (ThreadLocal* first = list)
  {
    const ThreadLocal destroyed = *first;
    list = destroyed.next;
    HeapFree(GetProcessHeap(), 0, first);
    destroyed.destroy(destroyed.object);
  }
}

static void NTAPI destroyAtThreadEnd(void*)
{
  destroyAll(lateThreadLocals);
  destroyAll(threadLocals);
}

void destroyLateThreadLocals() { destroyAll(lateThreadLocals); }

void attachThreadLocals()
{
  // (before the C library has a slot of its own: slots end in their order, and a destructor may use the C library)
  slot = FlsAlloc(destroyAtThreadEnd);
  isShuttingDown = reinterpret_cast<BOOLEAN(NTAPI*)()>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlDllShutdownInProgress"));
  CHECK(slot != FLS_OUT_OF_INDEXES && isShuttingDown);
}

// exit() runs the calling thread's first of all, and without the loader's lock. (Nothing is left when a thread ends.)
#ifdef _MSC_VER
static void destroyAtExit() { destroyAll(threadLocals); }
static bool addForExit() { return __tlregdtor(destroyAtExit) == 0; }
#else
static void destroyAtExit(void*) { destroyAll(threadLocals); }
static bool addForExit() { return __cxa_thread_atexit(destroyAtExit, nullptr, nullptr) == 0; }
#endif

static int addThreadLocal(void (*destroy)(void*), void* object)
{
  return (threadLocals || addForExit()) && add(threadLocals, destroy, object) ? 0 : -1;
}

static void callFunction(void* function) { reinterpret_cast<void (*)()>(function)(); }
}

using namespace __tsan;

extern "C"
{
// Visual C++'s, and kpp code's for both toolchains: one function of kpp's runs all of the thread's destructors of kpp code.
SANITIZER_INTERFACE_ATTRIBUTE int kpp_tsan___tlregdtor(void (*function)())
{
#ifdef _MSC_VER
  return addThreadLocal(callFunction, reinterpret_cast<void*>(function));
#else
  return add(lateThreadLocals, callFunction, reinterpret_cast<void*>(function)) ? 0 : -1;
#endif
}

// MinGW-w64's C++ code's.
SANITIZER_INTERFACE_ATTRIBUTE int kpp_tsan___cxa_thread_atexit(void (*destroy)(void*), void* object, void*)
{
  return addThreadLocal(destroy, object);
}
}
