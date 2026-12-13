// An assertion whose text calls a hook where it fails, the hook a macro of the build's choosing (Blender's
// bmesh_error.hh: BMESH_ASSERT calls _BMESH_DUMMY_ABORT(), `abort` where the build defines WITH_ASSERT_ABORT).
#pragma once

namespace blender {

void fail();

#ifdef WITH_FAIL_HOOK
#  define FAIL_HOOK fail
#else
#  define FAIL_HOOK() (void)0
#endif

#define CHECK_THAT(a) (void)((!(a)) ? (FAIL_HOOK(), 0) : 0)

}  // namespace blender
