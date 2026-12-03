/* An object-like macro that writes enumerators, and one that writes a switch's cases, through an X macro: libpng's
   PNG_KNOWN_CHUNKS in pngstruct.h's `typedef enum { PNG_KNOWN_CHUNKS PNG_INDEX_unknown } png_index;`, whose PNG_CHUNK
   writes `PNG_INDEX_IHDR = (0),` and so on, and in pngrutil.c's switch, where it writes `case png_IHDR: return
   PNG_INDEX_IHDR;` before its default. The parse read a name in capitals before an enumerator, and before a case's
   label or the switch's end, as an error ("expected ..."); each is now a macro's use (MacroDecl, MacroStmt), which the
   conversion writes out. */
#define KNOWN_CHUNKS \
  CHUNK(IHDR, 0) \
  CHUNK(PLTE, 1) \
  CHUNK(IDAT, 2) \
  CHUNK(IEND, 3)

#define CHUNK_NAME(a, b, c, d) (((unsigned)(a) << 24) | ((unsigned)(b) << 16) | ((unsigned)(c) << 8) | (unsigned)(d))
#define chunk_IHDR CHUNK_NAME(73, 72, 68, 82)
#define chunk_PLTE CHUNK_NAME(80, 76, 84, 69)
#define chunk_IDAT CHUNK_NAME(73, 68, 65, 84)
#define chunk_IEND CHUNK_NAME(73, 69, 78, 68)

typedef enum
{
#define CHUNK(name, index) INDEX_##name = (index),
  KNOWN_CHUNKS
#undef CHUNK
  INDEX_unknown
} chunk_index;

static chunk_index index_from_name(unsigned name)
{
  switch (name)
  {
#define CHUNK(cHNK, index) case chunk_##cHNK: return INDEX_##cHNK;
    KNOWN_CHUNKS
#undef CHUNK
    default:
      return INDEX_unknown;
  }
}

int main(void)
{
  if (index_from_name(chunk_IDAT) != INDEX_IDAT || index_from_name(CHUNK_NAME(116, 69, 88, 116)) != INDEX_unknown ||
      INDEX_unknown != 4)
    return 1;
  return 0;
}
