# Standard library performance

How kpp's containers (stdlib/core) are made fast, and how to compare them with the three C++ standard libraries.
What each container guarantees is [docs/stdlib/](stdlib/README.md); this page is how it is built.

## Measuring

`compiler\bench\stdlib\run.cmd [DIR]` builds and runs `compiler/bench/stdlib/bench.kpp` and its line-for-line C++
twin `bench.cpp`, micro-benchmarks of vectors, strings, sorting, hash tables and ordered maps, each returning a
checksum that must be the same in every column, and prints a markdown table of milliseconds, the best of 7 rounds:
- **kpp:** `kpp --release`, the program split into its usual modules.
- **kpp, 1 module:** `kpp --release --modules 1`, the same program as one module, so that clang can inline across
  files: a difference to the previous column is codegen's, not the library's.
- **MSVC STL:** clang `-O2 -std=c++20` on Windows.
- **libstdc++** (g++ `-O2`) and **libc++** (clang `-O2 -stdlib=libc++`), when WSL has the compilers. Linux has
  another allocator (glibc's malloc is faster than the Windows heap for small blocks) and another page-fault path,
  so compare these two columns for their algorithms, and kpp with the MSVC STL for the time itself.
- `DIR`: another standard library (`--std DIR`, an older one from `git archive`), for a before and after.

Every benchmark runs in a process of its own: the Windows heap's speed depends on what earlier code allocated, so
benchmarks run in one process would depend on their order. One that takes over a minute is cut off.

## How the containers are built

- **Small strings in place.** String keeps up to 22 characters in its 24 bytes (30 in 32 with 64-bit sizes,
  core/Sizes.kpp), as libc++ does; the last byte holds a small string's length or the mark of a heap block, and
  all-zero bytes are the empty string. Nothing points into the object (libstdc++'s points into itself), so a String
  stays bitwise relocatable and copying a small one is one copy of its bytes.
- **Growth.** Vector and String grow geometrically, and `reserve()` is exact. The slow paths are out of line
  (String's growing append is `[[noinline]]`), so the fast path inlines into its callers.
- **Moves.** Containers move their elements with the elements' move constructors, then destroy the old ones, as C++
  does (design.md 4), the hash tables' rehash included.
- **No trait for trivially copyable types.** Copy, resize and insert construct the elements in a plain loop over the
  destination, instead of one push_back each with its capacity check, and clang turns that loop into memcpy or
  memset for integers.
- **Searching.** String::find finds the candidates for a substring's first byte with memchr and compares them with
  memcmp, as libstdc++ and libc++ do.
- **Sorting.** `sort`, with or without a predicate, is introsort, as in the C++ libraries: quicksort around the
  median of three with an unguarded partition, heapsort past 2 log n levels, and a final insertion sort.
  `stableSort` sorts runs of 32 by insertion and merges them in passes between the range and one buffer, moving the
  elements.
- **Hash tables.** One open-addressing table with linear probing serves HashMap, HashSet, FastHashMap and
  FastHashSet: a byte per slot (empty, deleted, or seven bits of the key's hash, so most probes that miss never look
  at an entry), the slots at most 3/4 full. HashMap and HashSet keep each entry in a node of its own, as the
  specification requires (references survive growth, as std::unordered_map's do); FastHashMap and FastHashSet keep
  the entries in the slots, faster, with the weaker invalidation rule. An insert probes once; deleted slots are used
  again, and one becomes empty again when the next slot is empty; a table whose load is mostly deleted entries is
  rehashed at the same size; a copy keeps the slots' positions. The std unordered containers are node-based tables
  with a list per bucket, one allocation per element and pointers to chase on a lookup.
- **Hashing.** `hashBits` multiplies an integer by 2^64 over the golden ratio and folds the product's high half into
  its low half, so that aligned pointers do not land on every 16th slot. `hashBytes` takes eight bytes a step and
  ends with murmur3's finalizer (Hash.kpp).
- **Aliasing.** `v.push_back(v[0])`, `s.append(s)` and `v.insert(i, v[j])` work: the growth paths build the new
  element before they move the old ones, as the C++ libraries do, and a hash table copies a key that has to survive
  a rehash (compiler/tests/run/containers2.kpp).
- **Ordered maps.** Map, Set, MultiMap and MultiSet are red-black trees (stdlib/core/Map.kpp), as std::map is, with
  std's guarantees: entries never move ([stdlib-conformance.md](stdlib-conformance.md)). FastMap and FastSet
  (FastMap.kpp) are the faster alternative: a B-tree in the layout of Abseil's btree_map, nodes of up to 15 entries,
  split on the way down when inserting and refilled from a sibling or merged on the way down when erasing; keys of
  up to 8 bytes are searched linearly within a node, larger ones by bisection. Entries move between nodes, so every
  insert and erase invalidates iterators and references.
- **No prefetching** is written in the containers, as in the C++ libraries': the hardware prefetcher handles their
  linear scans.

Not built yet: an allocator of kpp's own (size-class free lists per thread, as mimalloc has). Small blocks from the
Windows heap cost more than from glibc's malloc, and the heap's speed depends on its history; an allocator of
kpp's own would make both the same on every system.
