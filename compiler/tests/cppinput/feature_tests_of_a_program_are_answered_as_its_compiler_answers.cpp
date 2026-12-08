// cppinput: a program's feature tests, clang's __has_cpp_attribute, __has_builtin, __has_feature and the like, which
// no -dM prints, are its build's compiler's: its conversion's system-macros-PLATFORM.txt lists the tests the compiler
// defines (`feature __has_cpp_attribute`) and its answer to each query the program's #if lines ask (`feature
// __has_cpp_attribute(likely) 201803L`; Blender's kpp/tools/system-macros.py asks clang), and each #if takes the
// branch the build takes. A C++ conversion had none of them defined: Blender's fast_float.h took its `#ifdef
// __has_cpp_attribute` fallback, and toml.hpp and Cycles' math_base.h their own `#define __has_builtin(x) 0`, where
// clang has each; here main returned 1.
#ifndef __has_feature
#  define __has_feature(x) 0
#endif
#ifndef __has_builtin
#  define __has_builtin(x) 0
#endif

#if __has_feature(address_sanitizer)
int sanitized() { return 1; }
#else
int sanitized() { return 0; }
#endif

#ifdef __has_cpp_attribute
#  if __has_cpp_attribute(likely) >= 201803L
#    define LIKELY_SPELLING 2
#  endif
#endif
#ifndef LIKELY_SPELLING
#  define LIKELY_SPELLING 0
#endif

#define HAS_ATTRIBUTE(x) __has_attribute(x)
#if HAS_ATTRIBUTE( noescape )
int noescapeAttribute() { return 3; }
#else
int noescapeAttribute() { return 0; }
#endif

#if __has_builtin(__builtin_add_overflow)
int overflowBuiltin() { return 4; }
#else
int overflowBuiltin() { return 0; }
#endif

// (a test the compiler does not define in C++: clang's __has_c_attribute is C's)
#if defined(__has_c_attribute)
int cAttribute() { return 5; }
#else
int cAttribute() { return 0; }
#endif

int main()
{
  return sanitized() == 0 && LIKELY_SPELLING == 2 && noescapeAttribute() == 3 && overflowBuiltin() == 4 && cAttribute() == 0 ? 0 : 1;
}
