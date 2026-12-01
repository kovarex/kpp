/* A header that a source file and another header include, after stdafx.h; it includes none of the macros' headers. */
#pragma once

struct PoolIDBase
{
};

template <typename T>
struct EMPTY_BASES PoolID : PoolIDBase
{
  T value;
};

inline SOCKET Invalid() { return -1; }
inline const char* Greet() { return GREETING " there"; }
