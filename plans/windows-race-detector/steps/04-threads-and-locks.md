# Step 4: threads and locks

Tell the runtime about threads and synchronization. Wrappers are called instead of the Windows functions (step 1's
table): each calls the real function and the runtime.

| Windows function | What the runtime is told |
|---|---|
| `AcquireSRWLockExclusive`/`Shared`, the `Try` forms, the releases | the matching mutex lock or unlock, write or read |
| `SleepConditionVariableSRW` | unlock before, lock after, also on a timeout |
| `WakeConditionVariable`, `WakeAllConditionVariable` | nothing: the lock orders the threads, as in pthreads |
| `CreateThread` | thread created; the start function is wrapped, and the new thread begins after its creator's writes |
| `WaitForSingleObject` on a thread's handle | when it succeeds, the waiter is after everything the thread did |
| `CloseHandle` on a thread's handle | the handle is forgotten; its value may be used again |

The table is `wrappedFunctions` in `compiler/src/Driver/ThreadSanitizer.cpp`; a wrapper is named `kpp_tsan_NAME`.

## Do

1. Write the wrappers in the runtime library over `__tsan_mutex_*`, `__tsan_acquire`, `__tsan_release` and the thread
   functions of `tsan_rtl.h`.
2. Register threads kpp did not start (thread pools, drivers, C libraries) in the TLS callback, when they attach. They
   have no known creator, so nothing orders them after one.
3. End a thread's state when it detaches. Reset the shadow of its stack, since Windows uses the addresses again.
4. Several threads may wait for one handle, so use acquire on a per-thread object, not TSan's join, which allows one.

## Specs first

New snippets for Windows, each with a racing and a clean form: `SharedMutex`, `ConditionVariable` with a timeout,
`detach`, `Atomic::wait`, and a callback on a Windows thread pool thread.

## Done when

`sanitize_thread_data_race_is_reported.kpp` reports on Windows and ends with exit code 66.
