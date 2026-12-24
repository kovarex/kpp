// A macro a header defines in a function's body, which its functions after that one name (the xxhash.h that OpenColorIO
// has: `#define XXH_SECRET_MERGEACCS_START 11` in XXH3_hashLong_64b_internal, named in XXH3_hashLong_128b_internal): a
// constant before the function, not its local. One that only its function names stays in it.
#pragma once

static inline int accumulate(int seed)
{
#define SECRET_LASTACC_START 7  /* not aligned on 8 */
  int acc = seed * SECRET_LASTACC_START;
#define ROUNDS 3
  for (int i = 0; i < ROUNDS; ++i)
    ++acc;
#define SECRET_MERGE_START 11
  return acc + SECRET_MERGE_START;
}

static inline int digest(int seed) { return accumulate(seed) - SECRET_LASTACC_START; }

inline int merge(int seed) { return digest(seed) * SECRET_MERGE_START; }
