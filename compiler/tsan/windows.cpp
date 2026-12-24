// kpp's part of ThreadSanitizer's runtime for Windows x86-64: what LLVM's own (third_party/tsan) defines only in its
// files for POSIX. Nothing is intercepted in the running program: kpp's modules name this runtime's functions instead.
// What is not written yet stops the program with a message: a detector that skipped a part would miss races silently.
#include "sanitizer_common/sanitizer_common.h"
#include "sanitizer_common/sanitizer_libc.h"
#include "sanitizer_common/sanitizer_libignore.h"
#include "sanitizer_common/sanitizer_stacktrace.h"
#include "shadow.h"
#include "threads.h"
#include "tsan_flags.h"
#include "tsan_interface.h"
#include "tsan_mman.h"
#include "tsan_platform.h"
#include "tsan_rtl.h"
#include "tsan_suppressions.h"

#include <stdio.h>

namespace __tsan
{
[[noreturn]] static void notWritten(const char* what)
{
  Printf("FATAL: ThreadSanitizer: %s is not written for Windows yet\n", what);
  Die();
}

void InitializePlatformEarly() {}
void InitializePlatform() {}

void WriteMemoryProfile(char*, uptr, u64) { notWritten("the memory profile (TSAN_OPTIONS=profile_memory)"); }

// The program keeps the system's heap (heap.cpp).
void ReplaceSystemMalloc() {}

static void finalize()
{
  ThreadState* thr = currentThread();
  processEndedThreads();
  printShadowSummary();
  const int failed = Finalize(thr);
  fflush(nullptr); // (Die loses what the program printed and the C library still has)
  if (failed)
    Die();
}

void InitializeInterceptors()
{
  if (Atexit(finalize))
  {
    Printf("FATAL: ThreadSanitizer: atexit failed\n");
    Die();
  }
}

// Zeroed, it ignores nothing. (LLVM has neither its constructor nor its list of the loaded modules on Windows.)
alignas(LibIgnore) static char libignorePlace[sizeof(LibIgnore)];
LibIgnore* libignore() { return reinterpret_cast<LibIgnore*>(libignorePlace); }

void InitializeLibIgnore()
{
  if (flags()->ignore_noninstrumented_modules)
    notWritten("TSAN_OPTIONS=ignore_noninstrumented_modules");
  const SuppressionContext& suppressions = *Suppressions();
  for (uptr i = 0; i < suppressions.SuppressionCount(); ++i)
    if (internal_strcmp(suppressions.SuppressionAt(i)->type, kSuppressionLib) == 0)
      notWritten("a called_from_lib suppression");
}

// Asked only for a range LLVM's GetThreadStackAndTls gives, which gives none on Windows (threads.cpp does).
void ImitateTlsWrite(ThreadState*, uptr, uptr) { notWritten("ImitateTlsWrite"); }

// Only a POSIX signal handler leaves something pending, or a state for a thread's end to free.
void ProcessPendingSignalsImpl(ThreadState*) { notWritten("a pending signal"); }
void PlatformCleanUpThreadState(ThreadState* thr) { CHECK_EQ(atomic_load_relaxed(&thr->signal_ctx), 0); }
}

using namespace __tsan;

// (not while the runtime itself starts, or a thread of it)
static bool isRecorded(ThreadState* thr, uptr size) { return size && thr->is_inited && !thr->ignore_interceptors; }

extern "C"
{
// kpp's own, called by the code it generates: nothing takes the functions an exception or a longjmp leaves off the call
// stack, so a handler asks for the depth its `try` had. Each is left by an event of its own, since a report rebuilds an
// earlier access' stack from the events.
SANITIZER_INTERFACE_ATTRIBUTE uptr __kpp_tsan_depth()
{
  ThreadState* thr = currentThread();
  return thr->shadow_stack_pos - thr->shadow_stack;
}

SANITIZER_INTERFACE_ATTRIBUTE void __kpp_tsan_unwind_to(uptr depth)
{
  ThreadState* thr = currentThread();
  while (static_cast<uptr>(thr->shadow_stack_pos - thr->shadow_stack) > depth)
    FuncExit(thr);
}

SANITIZER_INTERFACE_ATTRIBUTE void* __tsan_memcpy(void* to, const void* from, uptr size)
{
  ThreadState* thr = currentThread();
  if (isRecorded(thr, size))
  {
    const uptr pc = GET_CALLER_PC();
    MemoryAccessRange(thr, pc, reinterpret_cast<uptr>(to), size, true);
    MemoryAccessRange(thr, pc, reinterpret_cast<uptr>(from), size, false);
  }
  // (LLVM's memcpy of a value onto itself is allowed, C's is not)
  return __builtin_memmove(to, from, size);
}

SANITIZER_INTERFACE_ATTRIBUTE void* __tsan_memmove(void* to, const void* from, uptr size)
{
  ThreadState* thr = currentThread();
  if (isRecorded(thr, size))
  {
    const uptr pc = GET_CALLER_PC();
    MemoryAccessRange(thr, pc, reinterpret_cast<uptr>(to), size, true);
    MemoryAccessRange(thr, pc, reinterpret_cast<uptr>(from), size, false);
  }
  return __builtin_memmove(to, from, size);
}

SANITIZER_INTERFACE_ATTRIBUTE void* __tsan_memset(void* to, int value, uptr size)
{
  ThreadState* thr = currentThread();
  if (isRecorded(thr, size))
    MemoryAccessRange(thr, GET_CALLER_PC(), reinterpret_cast<uptr>(to), size, true);
  return __builtin_memset(to, value, size);
}
}

// LLVM's pass declares these in every module and calls them only with options kpp does not give it, but the link of an
// optimized build (ThinLTO) asks for each one declared.
#define UNCALLED(NAME) \
  extern "C" SANITIZER_INTERFACE_ATTRIBUTE void __tsan_##NAME(void*) { notWritten("__tsan_" #NAME); }
#define UNCALLED_OF_SIZE(SIZE) \
  UNCALLED(volatile_read##SIZE) UNCALLED(volatile_write##SIZE) \
  UNCALLED(unaligned_volatile_read##SIZE) UNCALLED(unaligned_volatile_write##SIZE) \
  UNCALLED(read_write##SIZE) UNCALLED(unaligned_read_write##SIZE)
UNCALLED_OF_SIZE(1)
UNCALLED_OF_SIZE(2)
UNCALLED_OF_SIZE(4)
UNCALLED_OF_SIZE(8)
UNCALLED_OF_SIZE(16)
UNCALLED(unaligned_read1)
UNCALLED(unaligned_write1)
