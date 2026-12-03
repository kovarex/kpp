/* Uses UNIT, which units.c defines before it includes wrap.h, which includes this file: C reads it with UNIT 10. The
   converter gave a header the macros of the files that include it, not those of their includers: UNIT was no name
   here. */
static int unit_times(int x)
{
  return x * UNIT;
}
