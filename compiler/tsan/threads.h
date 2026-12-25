#pragma once
#include "tsan_rtl.h"

namespace __tsan
{
class HeldBlocks;

// Not in the thread's own thread-local storage, which is gone when its end is processed.
struct ProgramThread
{
  ThreadState state; // (first: a ThreadState* of the runtime's is a ProgramThread*)
  ProgramThread* nextEnded;
  HeldBlocks* heldBlocks; // null until it frees one
  uptr errorNumber;       // where its errno is
  u64 created;            // when the system made it
};

// Gives the heap back what an ending thread freed.
void releaseHeldBlocks(ProgramThread* thread);

// Gives the main thread its state, before any other thread exists.
void attachMainThread();

// Has the destructors of a thread's thread_local variables run without the loader's lock.
void attachThreadLocals();

// Runs those of the thread that ends the program which come after the statics' destructors.
void destroyLateThreadLocals();

// Does what the threads that ended have left to do.
void processEndedThreads();

// After a wait for a handle: orders the thread after all of the thread the handle is of, if it is a thread's.
void acquireThreadEnd(ThreadState* thr, void* handle);

// The calling thread's state; a thread the runtime has not met, which kpp code did not start, becomes known here.
inline ThreadState* currentThread()
{
  ThreadState* thr = cur_thread();
  return LIKELY(thr) ? thr : EnterForeignThread();
}

// Whether the caller runs in a TLS callback or a DllMain, where Visual C++ libraries' thread_local variables are built. It
// may not wait there for this runtime's locks, whose holder may be loading dbghelp.dll for a report, and the runtime may
// not know the thread yet: a wrapper only calls the system's function.
bool holdsLoadersLock();

// What a wrapper does for its thread: a report's stack has the wrapper on top, called from the program's caller.
class WrapperScope
{
public:
  ThreadState* const thr;

  explicit WrapperScope(uptr caller) : thr(currentThread()) { FuncEntry(this->thr, caller); }
  ~WrapperScope() { FuncExit(this->thr); }
  WrapperScope(const WrapperScope&) = delete;
};
}
