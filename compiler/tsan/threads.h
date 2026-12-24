#pragma once
#include "tsan_rtl.h"

namespace __tsan
{
// Gives the main thread its state, before any other thread exists.
void attachMainThread();

// Does what the threads that ended have left to do.
void processEndedThreads();

// The calling thread's state; a thread the runtime has not met, which kpp code did not start, becomes known here.
inline ThreadState* currentThread()
{
  ThreadState* thr = cur_thread();
  return LIKELY(thr) ? thr : EnterForeignThread();
}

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
