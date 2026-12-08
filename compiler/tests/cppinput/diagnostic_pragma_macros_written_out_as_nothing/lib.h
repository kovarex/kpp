#pragma once

/* A library's diagnostic pragmas in macros, as json.hpp's hedley macros: clang's on clang, nothing elsewhere. */
#if defined(__clang__)
#define LIB_DIAGNOSTIC_PUSH _Pragma("clang diagnostic push")
#define LIB_DIAGNOSTIC_POP _Pragma("clang diagnostic pop")
#define LIB_DIAGNOSTIC_DISABLE_UNUSED _Pragma("clang diagnostic ignored \"-Wunused-function\"")
#else
#define LIB_DIAGNOSTIC_PUSH
#define LIB_DIAGNOSTIC_POP
#define LIB_DIAGNOSTIC_DISABLE_UNUSED
#endif

LIB_DIAGNOSTIC_PUSH
LIB_DIAGNOSTIC_DISABLE_UNUSED
LIB_DIAGNOSTIC_POP

namespace lib
{

class Twice
{
  public:
    LIB_DIAGNOSTIC_PUSH
    int of(int value) const
    {
        LIB_DIAGNOSTIC_DISABLE_UNUSED
        return value * 2;
    }
    LIB_DIAGNOSTIC_POP
};

}  // namespace lib
