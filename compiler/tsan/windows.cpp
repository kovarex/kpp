// kpp's part of ThreadSanitizer's runtime for Windows x86-64: what LLVM's own (third_party/tsan) defines only in its
// files for POSIX. Nothing is intercepted in the running program: kpp's modules name this runtime's functions instead.
// What is not written yet stops the program with a message: a detector that skipped a part would miss races silently.
#include "sanitizer_common/sanitizer_common.h"
#include "sanitizer_common/sanitizer_libc.h"
#include "sanitizer_common/sanitizer_libignore.h"
#include "sanitizer_common/sanitizer_stacktrace.h"
#include "tsan_flags.h"
#include "tsan_interface.h"
#include "tsan_mman.h"
#include "tsan_platform.h"
#include "tsan_rtl.h"
#include "tsan_suppressions.h"

namespace __tsan
{
[[noreturn]] static void notWritten(const char* what)
{
  Printf("FATAL: ThreadSanitizer: %s is not written for Windows yet\n", what);
  Die();
}

void InitializePlatformEarly() {}
void InitializePlatform()
{
  // LLVM's internal_start_thread starts nothing on Windows, so the background thread these options need would be missing.
  if (flags()->memory_limit_mb > 0 || flags()->flush_memory_ms > 0)
    notWritten("the background thread (TSAN_OPTIONS=memory_limit_mb, flush_memory_ms)");
}

void InitializeShadowMemory() { notWritten("the shadow memory (InitializeShadowMemory)"); }

void WriteMemoryProfile(char*, uptr, u64) { notWritten("the memory profile (TSAN_OPTIONS=profile_memory)"); }

// The program keeps the system's heap.
void ReplaceSystemMalloc() {}

static void finalize()
{
  if (Finalize(cur_thread()))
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

void ImitateTlsWrite(ThreadState*, uptr, uptr) { notWritten("a thread's thread-local storage (ImitateTlsWrite)"); }

// A report asks here for a heap block that is not in the runtime's own allocator, which no block of the program is in.
MBlock* JavaHeapBlock(uptr, uptr*)
{
  Printf("ThreadSanitizer: heap blocks are not looked up on Windows yet: this report does not say if its address is in one\n");
  return nullptr;
}

// Only a POSIX signal handler leaves something pending, or a state for a thread's end to free.
void ProcessPendingSignalsImpl(ThreadState*) { notWritten("a pending signal"); }
void PlatformCleanUpThreadState(ThreadState* thr) { CHECK_EQ(atomic_load_relaxed(&thr->signal_ctx), 0); }
}

using namespace __tsan;

// A thread the runtime does not know has no state to record an access in.
static bool isRecorded(ThreadState* thr, uptr size) { return size && thr->is_inited && !thr->ignore_interceptors; }

extern "C"
{
SANITIZER_INTERFACE_ATTRIBUTE void* __tsan_memcpy(void* to, const void* from, uptr size)
{
  ThreadState* thr = cur_thread_init();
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
  ThreadState* thr = cur_thread_init();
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
  ThreadState* thr = cur_thread_init();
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
