// A header whose inline namespace, opened and closed by the library's macros, holds a forward declaration alone, which
// kpp needs none of: the block goes with its `inline`, and the namespace around it (abseil's log_sink.h).
#pragma once
#include "config.h"
namespace lib {
LIB_NAMESPACE_BEGIN
class Entry;
LIB_NAMESPACE_END
}  // namespace lib
inline int sinks() { return 1; }
