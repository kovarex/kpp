/* A macro of storage words with a name shorter than its first word: vorbis's os.h `#define STIN static __inline__`
   (on Windows `static __inline`), before each of mdct.c's butterflies. The parse reads a storage macro's words in
   its name's place, and `STIN` has no room for `static`: the parse read a function of no storage, and the
   conversion wrote `static inline extern "C" int twice(...)` ("expected declaration"). Such a name is read as its
   first word, and the conversion writes all its words, as it writes FORCE_INLINE_TEMPLATE's (zstd's). */
#ifdef __GNUC__
#  define STIN static __inline__
#elif defined(_WIN32)
#  define STIN static __inline
#else
#  define STIN static
#endif
#define FORCE_INLINE_TEMPLATE static inline

STIN int twice(int x)
{
  return x * 2;
}

FORCE_INLINE_TEMPLATE int thrice(int x)
{
  return x * 3;
}

int main(void)
{
  return twice(2) == 4 && thrice(2) == 6 ? 0 : 1;
}
