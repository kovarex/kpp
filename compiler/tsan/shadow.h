#pragma once
#include "sanitizer_common/sanitizer_internal_defs.h"

namespace __tsan
{
// Commits the shadow and meta shadow of memory the program is about to use. Nothing depends on it: a page that is not
// committed is when it is first touched, by an exception a debugger may stop at.
void commitShadowOf(uptr address, uptr size);

// The first committed part of the shadow's or the meta shadow's [at, end), if any.
bool nextCommitted(uptr at, uptr end, uptr* from, uptr* to);

// What a run missed (accesses outside the layout), and with TSAN_OPTIONS=verbosity=1 what its shadow took.
void printShadowSummary();
}
