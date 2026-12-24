# Step 6: exceptions

The pass cannot add its exit call on the exception path for Windows (findings.md). A function left by an exception stays
on the runtime's call stack: later reports show wrong stacks, and a loop that throws would overflow it.

## Do

1. Two functions in the runtime: `__kpp_tsan_depth()`, the call stack's depth now, and `__kpp_tsan_unwind_to(depth)`,
   which calls `FuncExit` until it is reached, so that the trace a report is rebuilt from stays right too.
2. In codegen, for a sanitized Windows build: a function with a `catch` reads the depth on entry and unwinds to it where
   a handler begins.
3. The same for whatever else ends an exception: the test runner's guard, a thread's start function, a callback from C.
4. Destructors run during unwinding see extra frames below them; accept that, and say so in the docs.

## Check

- Inlining: the pass runs after it, so a read of the depth stays right in an inlined function.
- `longjmp` over kpp frames has the same problem and needs the same answer.

## Done when

A snippet that throws and catches a million times, then races, reports the race with the right two stacks.
