/* Two tables whose entries differ by platform inside their initializers, as OpenTTD's settings tables do
   (table/settings.h, settingsgen's output: a macOS entry in its gui table, a Windows one's place, macOS's own in its
   misc table): an #if group in a brace list, where no `when` or `if constexpr` stands, so that the merges write each
   table whole once for each text it has. Linux's and FreeBSD's conversions made one first (both tables differ), then
   Windows' against the two: the merge lines Windows' tables up with the two that the first merge wrote whole, the
   second after the first (each was a problem: "the platforms differ outside an #if group"). Windows' misc table is
   Linux's, so it is one block of both platforms; FreeBSD's own declaration a block of FreeBSD alone, not a block in
   one of Linux and FreeBSD (a C conversion's declarations at file scope are blocks; C++'s are `when`s, which keep
   their own conditions as these blocks do); FreeBSD's own comment a comment, in no `if constexpr` block, and
   TABLE_FLAG's comment, Windows' and the others' (an #if inside theirs), one comment. In pick, Windows' statement is
   Linux's (one block of both), and Linux's and FreeBSD's own statements blocks of their own, not blocks in one of the
   two; the asm statement of Windows and Linux, as OpenTTD's cpuid is theirs and not macOS's, a statement (one block of
   both), not a declaration, which a `when` would have and kpp refuses. */
struct entry
{
  const char *name;
  int value;
};

const struct entry gui_table[] = {
  {"scroll", 1},
#if defined(_WIN32)
  {"maximize", 4},
#endif
#if defined(__FreeBSD__)
  {"right_button", 2},
#endif
  {"zoom", 3},
};

#if defined(__FreeBSD__)
int hidpi_allowed = 1;
#endif

#if defined(__FreeBSD__)
/* (FreeBSD's alone: a comment, no code) */
#endif

#if defined(_WIN32)
#define TABLE_FLAG
#else
#  if defined(__GNUC__)
#    define TABLE_FLAG
#  endif
#endif

const struct entry misc_table[] = {
  {"fullscreen", 0},
#if defined(__FreeBSD__)
  {"hidpi", 5},
#endif
};

int pick(void)
{
  int picked = 0;
#if defined(_WIN32) || defined(__linux__)
  picked = 7;
#endif
#if defined(__FreeBSD__)
  picked = 9;
#endif
#if defined(__linux__)
  picked += 1;
#elif defined(__FreeBSD__)
  picked += 2;
#endif
#if defined(_WIN32) || defined(__linux__)
  __asm__ __volatile__("" : : : "memory");
#endif
  return picked;
}

int main(void)
{
  int entries = (int)(sizeof(gui_table) / sizeof(gui_table[0]) + sizeof(misc_table) / sizeof(misc_table[0]));
#if defined(_WIN32)
  return entries == 4 && gui_table[1].value == 4 && pick() == 7 ? 0 : 1;
#elif defined(__FreeBSD__)
  return entries == 5 && gui_table[1].value == 2 && misc_table[1].value == hidpi_allowed * 5 && pick() == 11 ? 0 : 1;
#else
  return entries == 3 && gui_table[1].value == 3 && pick() == 8 ? 0 : 1;
#endif
}
