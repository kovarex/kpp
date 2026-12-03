// cppinput: an #if that uses a function-like macro has the macro's body with its arguments, as C's preprocessor
// expands it (re2's sparse_array.h: `#define __has_feature(x) 0` where the compiler has no __has_feature, then
// `#if __has_feature(memory_sanitizer)`, whose branch calls MemorySanitizer's functions); arguments that hold
// parentheses and commas, a macro used in another's argument, `##`, `...` and __VA_ARGS__, and the macro's name
// without arguments, which C leaves a name, 0. The converter took any such use for 1.
#ifndef __has_feature
#define __has_feature(x) 0
#endif

#if __has_feature(memory_sanitizer)
int sanitized = 1;
#else
int sanitized = 0;
#endif

#define LIBRARY_VERSION 3
#define AT_LEAST(version) (LIBRARY_VERSION >= (version))
#define BOTH(a, b) ((a) && (b))
#define HAS(feature) HAVE_##feature
#define HAVE_THREADS 1
#define HAVE_SOCKETS 0
#define SECOND(a, b) (b)
#define LAST_OF_TWO(...) SECOND(__VA_ARGS__)
#define FIRST(x, ...) (x)
#define GONE
#undef GONE

#if AT_LEAST(2)
int recent = 1;
#else
int recent = 0;
#endif

#if AT_LEAST(4)
int newest = 1;
#else
int newest = 0;
#endif

#if BOTH(AT_LEAST((1 + 1) * 1), !defined(GONE))
int both = 1;
#else
int both = 0;
#endif

#if BOTH(AT_LEAST(1), defined(GONE))
int neither = 1;
#else
int neither = 0;
#endif

#if HAS(THREADS) && !HAS(SOCKETS)
int threads = 1;
#else
int threads = 0;
#endif

#if LAST_OF_TWO(0, 1) && FIRST(1, 0, 0)
int variadic = 1;
#else
int variadic = 0;
#endif

#if AT_LEAST
int named = 1;
#else
int named = 0;
#endif

int main()
{
  return sanitized == 0 && recent == 1 && newest == 0 && both == 1 && neither == 0 && threads == 1 && variadic == 1 && named == 0 ? 0 : 1;
}
