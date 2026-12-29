#pragma once

// One of the header's own, up to its end, and an #undef line of one that no file has before it.
#define FAILED(code) ((code) != 0)
inline bool broken(int code) { return FAILED(code); }
#undef FAILED
#undef FORMAT_STRING
