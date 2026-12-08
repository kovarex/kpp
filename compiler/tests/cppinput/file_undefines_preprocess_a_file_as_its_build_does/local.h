#pragma once

#ifdef WITH_FEATURE
inline int localValue() { return 10; }
#else
inline int localValue() { return 20; }
#endif
