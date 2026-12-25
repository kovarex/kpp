# Step 9: wider coverage

Each item stands alone. Order them by the false reports the game gives.

1. **KPP-Factorio.** A Windows form of its `debug-tsan` configuration; run its tests and sort the reports. Its
   suppressions file is written for Linux's names.
2. **Direct Win32 synchronization:** events, semaphores, `WaitForMultipleObjects`, overlapped I/O, thread pool work. A
   wrapper each in step 1's table, as the reports ask for them.
3. **The program's own C and C++ files** (SDL): instrument them with the same clang flags where kpp compiles them, and
   use the same wrappers. Until then their locks are unseen, and what they guard for kpp code gives false reports.
4. **An annotation for kpp code:** functions that say "this happens before that", for synchronization the runtime cannot
   see. They do nothing without the sanitizer.
5. **Prebuilt libraries and system DLLs** stay out of reach. Document it, and use suppressions.
6. **Blocks C code gets where kpp code freed one** (findings.md, "The heap" and "What it costs"): the false report the game meets
   most. A thread's `errno` is the case any kpp program can meet.
