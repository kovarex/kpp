#pragma once
// Its own only where no file read before it has one.
#ifndef LIMIT
#define LIMIT 100
#endif
#ifndef DEPTH
#define DEPTH 7
#endif
inline int limitOfSettings() { return LIMIT + DEPTH; }
