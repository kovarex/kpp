# Step 3: shadow memory

Give the runtime a layout for a Windows process, and commit its pages as they are used. The second risky step.

## Drafted layout

| Region | From | To |
|---|---|---|
| Program: stacks, heap, low images | `0000'0000'1000` | `0400'0000'0000` |
| Program: executables and DLLs | `7ff0'0000'0000` | `7fff'ffff'0000` |
| Shadow (2 bytes per byte) | `1000'0000'0000` | `2000'0000'0000` |
| Meta shadow (half a byte per byte) | `3000'0000'0000` | `3400'0000'0000` |

In `tsan_platform.h`'s terms: `kShadowMsk = 0x780000000000`, `kShadowXor = 0`, `kShadowAdd = 0x100000000000`,
`kMetaShadowBeg = 0x300000000000`. The arithmetic was checked by script (findings.md); `ShadowToMem` was not.

## Do

1. Add the layout as a C++ Windows mapping.
2. Reserve shadow and meta shadow before anything else can take the addresses: in a TLS callback, which runs before the
   program's initializers. If a reservation fails, stop with a message naming the address; never run without checking.
3. Commit pages in two ways: ahead of time for ranges the runtime is told about (thread stacks, the program's data, heap
   blocks), and in a vectored exception handler for the rest, 64 KB or more at a time. Committing ahead keeps a debugger
   from stopping at first-chance exceptions.
4. Keep a record of committed ranges. Reset the shadow by going through it, in place of `ZeroMmapFixedRegion`'s
   `memset` of everything.
5. An address outside the layout: count it and report the count at the end, so missed memory is never silent.

## Done when

- A single-threaded instrumented program runs to its end with the right output, for 100 starts in a row.
- A test that forces a shadow reset passes.
- Memory use is written into findings.md.
