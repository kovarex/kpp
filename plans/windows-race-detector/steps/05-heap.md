# Step 5: heap

Without this, a block freed by one thread and allocated again by another is reported as a race that is none.

## Do

1. Add to step 1's table: `malloc`, `calloc`, `realloc`, `free`, `_aligned_malloc`, `_aligned_free`, `_aligned_realloc`,
   `_strdup` and the others kpp code calls. Search the standard library and the converted game for the full list.
2. On allocation, record the block and reset its shadow (as `__tsan_malloc` in LLVM's `tsan_go.cpp`). On free, mark the
   range freed, so a later access from another thread is reported as a race with the free.
3. Accept blocks from the other side: C code's block freed by kpp code (unknown to the runtime), and the reverse (never
   seen freed; the next allocation at that address resets it).
4. Find a block from an address inside it, for reports: TSan asks its own allocator, which is not used here. Either
   a sorted map in the runtime or a search back through the meta shadow; choose by measuring.

## Done when

- `sanitize_thread_synchronized_is_clean.kpp` has no report, for 100 runs in a row.
- A snippet that passes blocks between threads through a `Mutex` is clean, and one that uses a block after another
  thread freed it is reported.

This is milestone 1.
