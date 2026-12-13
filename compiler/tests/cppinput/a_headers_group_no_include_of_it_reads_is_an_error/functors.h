// A header whose #if lines read a macro that its includers define otherwise, each to a value that drops pick(int)
#pragma once
#if LIB_CXXVER < 17
inline int pick(int) { return 1; }
#endif
inline int pick(long) { return 2; }
